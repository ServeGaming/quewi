#include "MainWindow.h"

#include "GoEngine.h"
#include "record/ShowRecorder.h"
#include "License.h"
#include "core/Features.h"
#include "UpdateChecker.h"
#include "UpdateInstaller.h"

#include <QDialog>
#include <QLockFile>
#include <QProgressDialog>
#include <QScopeGuard>
#include <QProcess>

#include <chrono>
#include <cstdlib>
#include <thread>

#include <QDesktopServices>

#include "audio/AudioCue.h"
#include "audio/AudioEngine.h"
#include "audio/AudioFile.h"
#include "core/CartGrid.h"
#include "core/CueList.h"
#include "core/CueListModel.h"
#include "core/MediaRelink.h"
#include "core/UndoCommands.h"
#include "core/Workspace.h"
#include "cues/FadeCue.h"
#include "cues/GroupCue.h"
#include "cues/MemoCue.h"
#include "cues/TargetingCue.h"
#include "cues/WaitCue.h"
#include "lighting/LightCue.h"
#include "lighting/LightingEngine.h"
#include "midi/MidiCue.h"
#include "midi/MidiEngine.h"
#include "midi/MidiInputEngine.h"
#include "osc/OscCue.h"
#include "osc/OscEngine.h"
#include "osc/OscPattern.h"
#include "show/JournalLock.h"
#include "show/ShowFile.h"
#include "video/CueConvert.h"
#include "video/VideoCue.h"
#include "video/VideoEngine.h"
#include "ui/AboutDialog.h"
#include "ui/WhatsNewDialog.h"
#include "ui/ActiveCuesPanel.h"
#include "ui/CartView.h"
#include "ui/MicRouting.h"
#include "ui/MixView.h"
#include "ui/MatrixView.h"
#include "collab/CollabGuest.h"
#include "collab/WorkspaceMirror.h"
#include "core/EditHistory.h"
#include "collab/CollabHost.h"
#include "ui/CollabDialog.h"
#include "ui/CollabPanel.h"
#include "osc/EosCueLists.h"
#include "mix/MixCue.h"
#include "ui/AudioEditorWindow.h"
#include "ui/VideoEditorWindow.h"
#include "ui/LightingDeskDialog.h"
#include "ui/LightingPanel.h"
#include "ui/ShowModeView.h"
#include "osc/EosFeedback.h"
#include "ui/CommandMenu.h"
#include "ui/LeaderKey.h"
#include "ui/MediaImportDialog.h"
#include "ui/Notifications.h"
#include "ui/NotificationsDialog.h"
#include "ui/FindReplaceDialog.h"
#include "ui/SafeKey.h"
#include "ui/ShortcutManager.h"
#include "ui/ShortcutsDialog.h"
#include "ui/ScriptWindow.h"
#include "ui/Theme.h"
#include "ui/CueListView.h"
#include "ui/PreflightDialog.h"
#include "ui/Inspector.h"
#include "ui/OscMonitor.h"
#include "ui/PatchEditorDialog.h"
#include "ui/ProjectionMappingDialog.h"
#include "ui/SpeakerPatchDialog.h"
#include "ui/PreferencesDialog.h"
#include "ui/TransportBar.h"

#include "core/PatchManager.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QAudioDevice>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMediaDevices>
#include <QPointer>
#include <QItemSelectionModel>
#include <QSet>
#include <QCheckBox>
#include <QSettings>
#include <QKeySequence>
#include <QMenu>
#include <QToolButton>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QDir>
#include <QCryptographicHash>
#include <QInputDialog>
#include <QLineEdit>
#include <QPushButton>
#include <QDockWidget>
#include <QSplitter>
#include <QStackedWidget>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <QUuid>
#include <QStatusBar>
#include <QTabBar>
#include <QUndoStack>
#include <QUrl>
#include <QUrlQuery>
#include <QSysInfo>
#include <QLocale>
#include <QVBoxLayout>
#include <QWidget>

namespace quewi {

namespace {
// Cue numbers are user-typed decimals (1, 1.5, 12.25). qFuzzyCompare can't
// compare against 0 (cue 0 never matched) and is relative, so use a small
// absolute tolerance everywhere a cue is looked up by number.
bool sameCueNumber(double a, double b) { return std::abs(a - b) < 1e-6; }
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    resize(1280, 800);
    setMinimumSize(720, 480);
    setAcceptDrops(true);
    m_oscEngine = std::make_unique<osc::OscEngine>(this);
    connect(m_oscEngine.get(), &osc::OscEngine::sendError, this, [this](const QString &reason) {
        statusBar()->showMessage(tr("OSC: %1").arg(reason), 4000);
        ui::Notifications::instance().post(
            ui::Notifications::Level::Warn, QStringLiteral("OSC"), reason);
    });
    registerOscRemoteHandlers();
    bindOscListener();
    m_audioEngine = std::make_unique<audio::AudioEngine>(this);
    connect(m_audioEngine.get(), &audio::AudioEngine::engineError, this,
            [this](const QString &reason) {
                statusBar()->showMessage(tr("Audio: %1").arg(reason), 5000);
                ui::Notifications::instance().post(
                    ui::Notifications::Level::Error, QStringLiteral("Audio"), reason);
            });
    {
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        const auto savedId = s.value(QStringLiteral("audio/defaultOutputDeviceId"))
                              .toByteArray();
        if (!savedId.isEmpty()) {
            for (const auto &dev : QMediaDevices::audioOutputs()) {
                if (dev.id() == savedId) {
                    m_audioEngine->setDefaultOutputDevice(dev);
                    break;
                }
            }
        }
    }
    m_lightingEngine = std::make_unique<lighting::LightingEngine>(this);
    m_videoEngine    = std::make_unique<video::VideoEngine>(this);
    // Apply any projection-mapping warps the user saved last session
    // before any cue fires — the windows are hidden until the first
    // visual cue lands but the per-screen quads are pre-loaded.
    ui::ProjectionMappingDialog::applyPersistedQuads(m_videoEngine.get());
    m_midiEngine     = std::make_unique<midi::MidiEngine>(this);
    m_midiInput      = std::make_unique<midi::MidiInputEngine>(this);
    connect(m_midiInput.get(), &midi::MidiInputEngine::messageReceived,
            this, &MainWindow::onMidiTrigger);
    {
        // Open the persisted input port (set in Preferences). Ignored if
        // the device isn't connected; the user can pick it again later.
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        const auto port = s.value(QStringLiteral("midi/inputPort")).toString();
        if (!port.isEmpty()) m_midiInput->openPort(port);
    }

    m_goEngine = std::make_unique<GoEngine>(this);
    m_goEngine->setAudioEngine(m_audioEngine.get());
    m_goEngine->setLightingEngine(m_lightingEngine.get());
    m_goEngine->setVideoEngine(m_videoEngine.get());
    m_goEngine->setOscEngine(m_oscEngine.get());
    m_goEngine->setMidiEngine(m_midiEngine.get());
    connect(m_goEngine.get(), &GoEngine::statusMessage, this,
            [this](const QString &m) { statusBar()->showMessage(m, 2500); });
    registerOscApiV5();
    registerOscMatrix();
    registerOscRecord();
    // Cross-list cue links: when any cue fires, fire its linked partner too.
    connect(m_goEngine.get(), &GoEngine::cueFired, this,
            [this](cues::Cue *c) { fireLinkedFor(c); });
    // Show Mode's "last GO": the most recent cue fired from the list GO runs.
    connect(m_goEngine.get(), &GoEngine::cueFired, this, [this](cues::Cue *c) {
        auto *list = m_workspace ? m_workspace->activeCueList() : nullptr;
        if (!list || !c) return;
        for (int r = 0; r < list->cueCount(); ++r)
            if (list->cueAt(r) == c) { m_lastFiredCue = c; return; }
    });
    connect(m_goEngine.get(), &GoEngine::gotoRequested, this,
            [this](core::CueId id) {
                // Search the list the cue view is showing — m_model's rows are
                // what setCurrentIndex indexes into.
                auto *list = m_model ? m_model->cueList() : nullptr;
                if (!list) return;
                // A per-list GO can fire a Goto in a list that isn't on screen:
                // that list's own standby moves, not the visible view.
                if (m_workspace) {
                    for (const auto &other : m_workspace->cueLists()) {
                        if (other.get() == list
                            || other->kind() != core::CueList::Kind::Normal) continue;
                        for (int row = 0; row < other->cueCount(); ++row)
                            if (auto *c = other->cueAt(row); c && c->id() == id) {
                                setListStandby(other.get(), c);
                                m_playheadJumped = true;
                                return;
                            }
                    }
                }
                for (int row = 0; row < list->cueCount(); ++row) {
                    if (auto *c = list->cueAt(row); c && c->id() == id) {
                        m_cueListView->setCurrentIndex(m_model->index(row, 0));
                        // Tell onGoRequested not to advance over our jump (a
                        // zero-pre-wait Goto fires inside it, so its normal
                        // "advance past the fired cue" used to undo the Goto).
                        m_playheadJumped = true;
                        return;
                    }
                }
            });

    m_shortcuts = new ui::ShortcutManager(this);

    // Transport QActions — rebindable. Spacebar GO is also still wired
    // directly on the cue list view as a key event (so it works when the
    // cue list has focus regardless of the global shortcut).
    m_actGo = new QAction(tr("GO"), this);
    addAction(m_actGo);
    m_actGo->setShortcutContext(Qt::WindowShortcut);
    // GO from this computer's keyboard / mouse (the action, the transport and
    // Show Mode buttons, the cue list's Space) goes through the safe-key check;
    // remote GO (OSC) calls onGoRequested directly.
    connect(m_actGo, &QAction::triggered, this, &MainWindow::requestLocalGo);

    m_actPanic = new QAction(tr("Panic"), this);
    addAction(m_actPanic);
    m_actPanic->setShortcutContext(Qt::ApplicationShortcut);
    connect(m_actPanic, &QAction::triggered, this, [this] {
        if (m_goEngine) m_goEngine->cancelAll(0.05);
        m_pendingLinkFires.clear();
        // A guest's Panic also stops the host, when the host lets guests GO.
        if (collabGuestJoined() && m_collabGuest->canGo()) {
            m_collabGuest->requestPanic();
            statusBar()->showMessage(tr("PANIC sent to the host"), 2000);
            return;
        }
        statusBar()->showMessage(tr("PANIC: all output stopped"), 2000);
    });

    // Pause is a real pause now: playing audio/video freeze in place along
    // with every pending pre-wait/continue, and pressing it again resumes
    // them. It used to be a disguised panic — audio stopped for good and the
    // lighting rig snapped to black.
    m_actPause = new QAction(tr("Pause"), this);
    addAction(m_actPause);
    m_actPause->setShortcutContext(Qt::ApplicationShortcut);
    connect(m_actPause, &QAction::triggered, this, [this] {
        if (!m_goEngine) return;
        if (m_goEngine->isFadePaused()) {
            m_goEngine->fadeInAndResume(fadePauseSeconds());
            statusBar()->showMessage(tr("Fading back in"), 2000);
        } else if (m_goEngine->isPaused()) {
            m_goEngine->resumeAll();
            statusBar()->showMessage(tr("Resumed"), 2000);
        } else {
            m_goEngine->pauseAll();
            statusBar()->showMessage(tr("Paused — press Pause again to resume"), 4000);
        }
    });

    m_actFadeAll = new QAction(tr("Fade All"), this);
    addAction(m_actFadeAll);
    m_actFadeAll->setShortcutContext(Qt::ApplicationShortcut);
    connect(m_actFadeAll, &QAction::triggered, this, [this] {
        // Audio, video AND lights fade over 2 s (lights used to cut to black).
        if (m_goEngine) m_goEngine->fadeAll(2.0);
        m_pendingLinkFires.clear();
        statusBar()->showMessage(tr("Fade All: 2 s fade-out of sound, video and lights"), 3000);
    });

    // Fade & Pause: the music fades out and pauses; Fade In & Resume brings it
    // back (and what the Fade All button does on a hold / while fade-paused).
    m_actFadePause = new QAction(tr("Fade && Pause"), this);
    addAction(m_actFadePause);
    m_actFadePause->setShortcutContext(Qt::ApplicationShortcut);
    connect(m_actFadePause, &QAction::triggered, this, [this] {
        if (!m_goEngine || m_goEngine->isFadePaused()) return;
        m_goEngine->setFadePauseSeconds(fadePauseSeconds());
        m_goEngine->fadeOutAndPause(fadePauseSeconds());
        statusBar()->showMessage(tr("Fading out and pausing — Fade In or Resume to bring it back"), 4000);
    });
    m_actFadeInResume = new QAction(tr("Fade In && Resume"), this);
    addAction(m_actFadeInResume);
    m_actFadeInResume->setShortcutContext(Qt::ApplicationShortcut);
    connect(m_actFadeInResume, &QAction::triggered, this, [this] {
        if (!m_goEngine) return;
        if (m_goEngine->isFadePaused()) {
            m_goEngine->fadeInAndResume(fadePauseSeconds());
            statusBar()->showMessage(tr("Fading back in"), 2000);
        } else if (m_goEngine->isPaused()) {
            m_goEngine->resumeAll();
        }
    });

    // Register every meaningful shortcut. Defaults match what was
    // previously hard-coded; users can rebind via Tools → Shortcuts.
    auto regAction = [this](const char *id, const char *label, QAction *a, const QKeySequence &def) {
        if (!a) return;
        m_shortcuts->registerAction(QString::fromLatin1(id), tr(label), a, def);
    };
    regAction("transport.go",       "GO",       m_actGo,      QKeySequence(Qt::Key_Space));
    regAction("transport.panic",    "Panic",    m_actPanic,   QKeySequence(QStringLiteral("Esc")));
    regAction("transport.pause",    "Pause",    m_actPause,   QKeySequence(QStringLiteral("Ctrl+.")));
    regAction("transport.fadeall",  "Fade All", m_actFadeAll, QKeySequence(QStringLiteral("Ctrl+Shift+.")));
    regAction("transport.fadepause",    "Fade & Pause",      m_actFadePause,    QKeySequence());
    regAction("transport.fadeinresume", "Fade In & Resume",  m_actFadeInResume, QKeySequence());

    // GO Lights — the Matrix List's own button for the desk's next cue. Not
    // in a menu Show Mode locks, and a no-op unless the Matrix List is up.
    m_actGoLights = new QAction(tr("GO Lights"), this);
    addAction(m_actGoLights);
    m_actGoLights->setShortcutContext(Qt::WindowShortcut);
    connect(m_actGoLights, &QAction::triggered, this, &MainWindow::goLights);
    regAction("transport.golights", "GO Lights (Matrix List)", m_actGoLights,
              QKeySequence(QStringLiteral("Ctrl+Shift+G")));
    // GO Both: quewi's GO + GO Lights together. No default key (Space is GO,
    // Ctrl+Shift+G is GO Lights); one can be set in Tools → Shortcuts.
    m_actGoBoth = new QAction(tr("GO Both"), this);
    addAction(m_actGoBoth);
    m_actGoBoth->setShortcutContext(Qt::WindowShortcut);
    connect(m_actGoBoth, &QAction::triggered, this, &MainWindow::goBoth);
    regAction("transport.goboth", "GO Both: sound + lights (Matrix List)", m_actGoBoth, QKeySequence());
    // ADVANCE: out of a vamp, on from a hold, past a skip. Right arrow, as in
    // Stage|Tracks — live only while something is waiting for it.
    m_actAdvance = new QAction(tr("Advance (vamp / hold / skip)"), this);
    addAction(m_actAdvance);
    m_actAdvance->setShortcutContext(Qt::WindowShortcut);
    m_actAdvance->setEnabled(false);
    connect(m_actAdvance, &QAction::triggered, this, &MainWindow::requestAdvance);
    regAction("transport.advance", "Advance (vamp / hold / skip)", m_actAdvance, QKeySequence(Qt::Key_Right));
    m_actLightsBack = new QAction(tr("Lights Back"), this);
    addAction(m_actLightsBack);
    m_actLightsBack->setShortcutContext(Qt::WindowShortcut);
    connect(m_actLightsBack, &QAction::triggered, this, &MainWindow::lightsBack);
    regAction("transport.lightsback", "Lights Back (Matrix List)", m_actLightsBack,
              QKeySequence(QStringLiteral("Ctrl+Shift+B")));
    // Stop has no default key: a stray chord shouldn't stop the lights.
    m_actLightsStop = new QAction(tr("Lights Stop"), this);
    addAction(m_actLightsStop);
    m_actLightsStop->setShortcutContext(Qt::WindowShortcut);
    connect(m_actLightsStop, &QAction::triggered, this, &MainWindow::lightsStop);
    regAction("transport.lightsstop", "Lights Stop (Matrix List)", m_actLightsStop, QKeySequence());
    // The command menu's leader key (default `): tap for the key menu, hold +
    // letter to jump straight to a category or a pinned action. Registers
    // itself as "commandmenu.leader" so it's rebindable like the rest.
    auto *leader = new ui::LeaderKey(m_shortcuts, this);
    connect(leader, &ui::LeaderKey::tapped, this, [this] { showCommandMenu(true); });
    connect(leader, &ui::LeaderKey::chord, this, [this](QChar c) { showCommandMenu(true, QString(c)); });

    buildLayout();
    buildMenus();

    // The safe key (Preferences → Show Mode). With a modifier as the safe
    // key, "Shift+Space" has to reach GO although GO's shortcut is Space:
    // the safe key's filter hands those chords over here.
    {
        auto *safe = ui::SafeKey::instance();
        auto syncKeys = [this, safe] {
            safe->setGoKey(m_actGo->shortcut().isEmpty() ? QKeySequence(Qt::Key_Space)
                                                         : m_actGo->shortcut());
        };
        syncKeys();
        connect(m_actGo, &QAction::changed, this, syncKeys);
        connect(safe, &ui::SafeKey::goChord, this, [this] {
            if (m_actGo && m_actGo->isEnabled()) onGoRequested();
        });
        connect(safe, &ui::SafeKey::deleteChord, this, [this] {
            // Only where Delete itself works: the cue list, outside Show Mode.
            if (m_showMode || !m_cueListView) return;
            auto *fw = QApplication::focusWidget();
            if (fw && (fw == m_cueListView || m_cueListView->isAncestorOf(fw))) deleteSelectedCue();
        });
    }

    // The stage-manager screens drive the same actions as the transport.
    connect(m_showModeView, &ui::ShowModeView::goPressed, m_actGo, &QAction::trigger);
    connect(m_showModeView, &ui::ShowModeView::goLightsPressed, this, &MainWindow::goLights);
    connect(m_showModeView, &ui::ShowModeView::advancePressed, this, &MainWindow::requestAdvance);
    connect(m_showModeView, &ui::ShowModeView::lightsBackPressed, this, &MainWindow::lightsBack);
    connect(m_showModeView, &ui::ShowModeView::lightsStopPressed, this, &MainWindow::lightsStop);
    connect(m_showModeView, &ui::ShowModeView::pausePressed, m_actPause, &QAction::trigger);
    connect(m_showModeView, &ui::ShowModeView::fadeAllPressed, m_actFadeAll, &QAction::trigger);
    connect(m_showModeView, &ui::ShowModeView::fadeAllHeld, m_actFadePause, &QAction::trigger);
    connect(m_showModeView, &ui::ShowModeView::fadeInPressed, m_actFadeInResume, &QAction::trigger);
    connect(m_showModeView, &ui::ShowModeView::panicPressed, m_actPanic, &QAction::trigger);
    connect(m_showModeView, &ui::ShowModeView::exitRequested, this, [this] {
        if (!m_actShowMode || !m_showMode) return;
        m_actShowMode->setChecked(false);
        toggleShowMode();                 // asks for the PIN if one is set
    });
    connect(m_showModeView, &ui::ShowModeView::armedToggled,
            m_goEngine.get(), &GoEngine::setTriggersArmed);
    connect(m_lightingPanel, &ui::LightingPanel::armedToggled,
            m_goEngine.get(), &GoEngine::setTriggersArmed);
    connect(m_lightingPanel, &ui::LightingPanel::deskSettingsRequested, this, [this] {
        if (ui::LightingDeskDialog::edit(this)) syncDeskFeedback();
    });

    // Reading the desk back. The setting can change from Preferences, the
    // audio editor or a remote, so it's watched rather than pushed.
    m_eosFeedback = new osc::EosFeedback(this);
    // The desk's cue lists, for the Matrix List — over the same connection.
    m_eosCueLists = new osc::EosCueLists(m_eosFeedback, this);
    if (m_matrixView) m_matrixView->setDesk(m_eosCueLists, m_eosFeedback);
    connect(m_eosCueLists, &osc::EosCueLists::cuesChanged, this, &MainWindow::onDeskCuesRead);
    m_deskWatch = new QTimer(this);
    m_deskWatch->setInterval(2000);
    connect(m_deskWatch, &QTimer::timeout, this, [this] {
        syncDeskFeedback();
        syncMatrixWatch();     // a Matrix List's desk list may have changed
    });
    m_deskWatch->start();
    syncDeskFeedback(true);

    resetWorkspace();
    statusBar()->showMessage(tr("Ready"));

    // Notification badge — clickable QPushButton on the right side of
    // the status bar. Shows the unread count whenever post() lands in
    // Notifications::instance() while the inbox isn't open.
    m_notifBadge = new QPushButton(this);
    m_notifBadge->setFlat(true);
    m_notifBadge->setCursor(Qt::PointingHandCursor);
    const auto &tkB = ui::Theme::tokens();
    m_notifBadge->setStyleSheet(QStringLiteral(
        "QPushButton { color: %1; padding: 2px 8px; border: none; "
        "background: transparent; }"
        "QPushButton:hover { color: %2; }")
        .arg(tkB.warn.name(), tkB.warnBright.name()));
    m_notifBadge->setVisible(false);
    statusBar()->addPermanentWidget(m_notifBadge);

    // Audio memory readout. Sits permanently on the right of the
    // status bar so the operator sees decoded-residency at a glance
    // and notices when the show is approaching the budget. Polled at
    // 0.5 Hz — cheap walk of the workspace.
    m_memLabel = new QLabel(this);
    m_memLabel->setStyleSheet(QStringLiteral(
        "color:%1; padding:2px 8px;").arg(ui::Theme::tokens().ink40.name()));
    statusBar()->addPermanentWidget(m_memLabel);
    m_memTimer = new QTimer(this);
    m_memTimer->setInterval(2000);
    connect(m_memTimer, &QTimer::timeout, this, &MainWindow::refreshMemReadout);
    m_memTimer->start();
    refreshMemReadout();
    connect(m_notifBadge, &QPushButton::clicked,
            this, &MainWindow::showNotifications);
    connect(&ui::Notifications::instance(), &ui::Notifications::posted,
            this, [this](const ui::Notifications::Entry &e) {
                ++m_unreadNotifs;
                refreshNotifBadge();
                if (e.level == ui::Notifications::Level::Error)
                    statusBar()->showMessage(tr("⚠ %1").arg(e.message), 4000);
            });

    // Restore window geometry + dock layout from the previous session.
    // Done after buildLayout/buildMenus so every dock and toolbar
    // exists for restoreState() to match by objectName. Guard against
    // a stale state blob (eg. dock object renamed) by ignoring failure
    // — the default layout from buildLayout() stays in effect.
    {
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        const auto geom  = s.value(QStringLiteral("ui/mainGeometry")).toByteArray();
        const auto state = s.value(QStringLiteral("ui/mainState")).toByteArray();
        if (!geom.isEmpty())  restoreGeometry(geom);
        if (!state.isEmpty()) restoreState(state);
    }

    // Offer recovery after the main window is on screen.
    // Crash recovery is offered by main() once the window exists and BEFORE
    // the Welcome dialog / a command-line show (it used to be scheduled from
    // here, so it popped up over the Welcome dialog, and whatever was chosen
    // there then silently replaced the recovered show).

    // The startup pop-ups (update check, failed-update notice, What's new) are
    // scheduled by runStartupChecks(), which main() calls after the Welcome
    // dialog has closed and the window is shown.
}

void MainWindow::runStartupChecks()
{
    // Silent update check on startup. Three-second delay so it doesn't
    // contend with the cold-start path; the user-facing dialog only
    // appears if a newer release is actually published.
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    if (s.value(QStringLiteral("update/checkOnStartup"), true).toBool()) {
        QTimer::singleShot(3000, this, [this]{ checkForUpdates(false); });
    }

    // If a prior update install failed, the elevated helper left a flag
    // file (it can't pop its own UI). Surface it now so a silent failure
    // can't happen twice — and point the user at the installer it kept.
    QTimer::singleShot(1500, this, [this]{
        const QString flag = QStandardPaths::writableLocation(
            QStandardPaths::AppDataLocation)
            + QStringLiteral("/update-failed.flag");
        QFile f(flag);
        if (!f.exists()) return;
        QString msg = tr("The last update didn't finish installing.");
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            const QString detail = QString::fromUtf8(f.readAll()).trimmed();
            f.close();
            if (!detail.isEmpty()) msg = detail;
        }
        QFile::remove(flag);
        QMessageBox::warning(this, tr("Update didn't install"), msg);
    });

    // After an update, show "what's new" once for the new version. Fires after
    // the update-failed check so the two never overlap; no-op on a fresh
    // install or when the version is unchanged.
    QTimer::singleShot(1800, this, [this] {
        ui::WhatsNewDialog::maybeShowForThisVersion(this);
    });
}

MainWindow::~MainWindow() = default;

void MainWindow::buildLayout()
{
    auto *central = new QWidget(this);
    auto *centralCol = new QVBoxLayout(central);
    centralCol->setContentsMargins(0, 0, 0, 0);
    centralCol->setSpacing(0);

    // Show Mode strip — full-bleed across the top so it can't be missed.
    m_showModeStrip = new QWidget(central);
    m_showModeStrip->setObjectName(QStringLiteral("showModeStrip"));
    {
        auto *hb = new QHBoxLayout(m_showModeStrip);
        hb->setContentsMargins(0, 0, 0, 0);
        hb->setSpacing(0);
        auto *lbl = new QLabel(tr("Show Mode  ·  Operator controls only"),
                               m_showModeStrip);
        lbl->setObjectName(QStringLiteral("showModeStripLabel"));
        lbl->setAlignment(Qt::AlignCenter);
        hb->addWidget(lbl);
    }
    m_showModeStrip->hide();
    centralCol->addWidget(m_showModeStrip, 0);

    // The actual content area is a margined container so the panes sit
    // as floating cards on the deep-bg canvas.
    auto *content = new QWidget(central);
    // Show Mode swaps the whole working screen for the stage-manager view.
    m_modeStack = new QStackedWidget(central);
    m_modeStack->addWidget(content);
    m_showModeView = new ui::ShowModeView(m_modeStack);
    m_showModeView->setObjectName(QStringLiteral("showModeView"));
    m_showModeView->setSnapshotProvider([this] { return buildShowSnapshot(); });
    m_modeStack->addWidget(m_showModeView);
    centralCol->addWidget(m_modeStack, 1);
    auto *outer = new QVBoxLayout(content);
    outer->setContentsMargins(8, 8, 8, 8);
    outer->setSpacing(8);

    m_listTabs = new QTabBar(central);
    m_listTabs->setObjectName(QStringLiteral("cueListTabs"));
    m_listTabs->setExpanding(false);
    m_listTabs->setDocumentMode(true);
    m_listTabs->setTabsClosable(false);
    m_listTabs->setMovable(true);   // drag to reorder cue lists
    connect(m_listTabs, &QTabBar::currentChanged, this, &MainWindow::onTabSelected);
    connect(m_listTabs, &QTabBar::tabBarDoubleClicked, this, [this](int){ renameCueListTab(); });
    // The tab bar reorders itself on drag; sync the model order (undoable, so
    // the new order is dirty-tracked and persists via each list's `ord`).
    connect(m_listTabs, &QTabBar::tabMoved, this, [this](int from, int to) {
        if (m_workspace)
            m_workspace->undoStack()->push(
                new core::MoveCueListCommand(m_workspace.get(), from, to));
    });
    // Right-click a tab → detach that cue list into its own window.
    m_listTabs->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_listTabs, &QWidget::customContextMenuRequested, this,
            [this](const QPoint &pos) {
        const int idx = m_listTabs->tabAt(pos);
        if (idx < 0) return;
        QMenu menu(this);
        menu.addAction(tr("Detach to window"), this, [this, idx]{ detachCueListTab(idx); });
        menu.addSeparator();
        menu.addAction(tr("Delete cue list…"), this, [this, idx]{ removeCueListAt(idx); });
        menu.exec(m_listTabs->mapToGlobal(pos));
    });

    // Cue list pane: filter line on top, view fills the rest. Wrapping
    // them in one widget keeps the central layout clean.
    auto *cuePane = new QWidget(central);
    cuePane->setMinimumWidth(280);
    auto *cuePaneV = new QVBoxLayout(cuePane);
    cuePaneV->setContentsMargins(0, 0, 0, 0);
    cuePaneV->setSpacing(4);

    auto *filterEdit = new QLineEdit(cuePane);
    filterEdit->setObjectName(QStringLiteral("cueListFilter"));
    filterEdit->setPlaceholderText(tr("Filter cues — name, type, or number"));
    filterEdit->setClearButtonEnabled(true);

    m_cueListView = new ui::CueListView(cuePane);
    cuePaneV->addWidget(filterEdit);
    cuePaneV->addWidget(m_cueListView, 1);
    connect(filterEdit, &QLineEdit::textChanged, m_cueListView,
            &ui::CueListView::setFilterText);

    // Cart view sits next to the cue list inside a QStackedWidget. The
    // View menu toggles which one's visible — they share the workspace
    // data, so the same GO logic, undo stack, and inspector all work
    // in either mode.
    m_cartView = new ui::CartView(central);
    connect(m_cartView, &ui::CartView::fireRequested,
            this, &MainWindow::fireSoundboardCue);
    // "Send to mic": keep the live microphone passthrough in step with the
    // soundboard's Mic settings (and start it now if it was left on).
    connect(ui::MicRouting::instance(), &ui::MicRouting::inputChanged,
            this, &MainWindow::applyMicPassthrough);
    connect(ui::MicRouting::instance(), &ui::MicRouting::changed, this, [this] {
        if (m_audioEngine && m_audioEngine->liveInputActive())
            m_audioEngine->setLiveInputGain(ui::MicRouting::instance()->inputGainDb());
    });
    QTimer::singleShot(0, this, &MainWindow::applyMicPassthrough);
    connect(m_cartView, &ui::CartView::fileDropped,
            this, &MainWindow::onCartFileDropped);
    connect(m_cartView, &ui::CartView::importUrlRequested,
            this, &MainWindow::importToPad);
    connect(m_cartView, &ui::CartView::stopAllRequested,
            this, &MainWindow::stopSoundboard);
    connect(m_cartView, &ui::CartView::editCueRequested,
            this, &MainWindow::openAudioEditor);

    // The live-mixing page: a DCA cue grid plus a console connection. Same
    // arrangement as the soundboard — its own page, its own tab kind, and it
    // never disturbs the set list that's running the show.
    m_mixView = new ui::MixView(central);
    connect(m_mixView, &ui::MixView::statusMessage, this,
            [this](const QString &t) { statusBar()->showMessage(t, 6000); });

    m_centerStack = new QStackedWidget(central);
    m_centerStack->addWidget(cuePane);     // index 0 = list view
    m_centerStack->addWidget(m_cartView);  // index 1 = cart view
    m_centerStack->addWidget(m_mixView);   // index 2 = mix view

    // The Matrix List: quewi's cues and the lighting desk's in one running
    // order. GO stays quewi's GO (its source list is the GO context while
    // it's up); "make standby" moves the cue list's playhead.
    m_matrixView = new ui::MatrixView(central);
    m_centerStack->addWidget(m_matrixView); // index 3 = matrix view
    // A stacked widget is as wide as its WIDEST page, shown or not: the
    // soundboard (1025 px) and Matrix List pages held the cue list's side of
    // the window that wide all the time, so the Inspector was squeezed down
    // whatever width you gave it. Only the page on screen claims width.
    for (QStackedWidget *stack : { m_centerStack, m_modeStack }) {
        auto onlyCurrentClaims = [stack](int current) {
            for (int i = 0; i < stack->count(); ++i)
                stack->widget(i)->setSizePolicy(
                    i == current ? QSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred)
                                 : QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored));
            stack->updateGeometry();
        };
        connect(stack, &QStackedWidget::currentChanged, this, onlyCurrentClaims);
        onlyCurrentClaims(stack->currentIndex());
    }
    wireMatrixView(m_matrixView);
    connect(m_matrixView, &ui::MatrixView::standbyRequested, this, [this](const QUuid &id) {
        auto *list = m_model ? m_model->cueList() : nullptr;
        if (!list || !m_cueListView) return;
        for (int r = 0; r < list->cueCount(); ++r)
            if (auto *c = list->cueAt(r); c && c->id() == id) {
                m_cueListView->setCurrentIndex(m_model->index(r, 0));
                syncSelectionUi();
                return;
            }
    });
    // Remotes: the merged list changed shape — ask again.
    connect(m_matrixView->model(), &QAbstractItemModel::modelReset, this, [this] {
        if (auto *l = m_matrixView->cueList())
            pushOscNotify(QStringLiteral("/quewi/notify/matrix/changed"),
                          {osc::Argument::s(l->id().toString())});
    });
    m_matrixView->setLiveProvider([this] {
        ui::MatrixLive live;
        if (auto *c = m_cueListView ? m_cueListView->nextCue() : nullptr) live.standby = c->id();
        live.running = m_runningCueIds;
        return live;
    });

    // Inspector lives inside a QDockWidget so users can tear it off
    // onto a second monitor (the "I want my edit surface big" case)
    // or hide it entirely (operator-only desk). The dock state is
    // persisted in QSettings via saveState/restoreState, so the
    // layout survives restarts.
    // Classic unless View → Inspector Design says otherwise (MainWindowInspector.cpp).
    m_inspector = new ui::Inspector(this, savedInspectorDesign() == QLatin1String("new")
                                              ? ui::Inspector::Design::New
                                              : ui::Inspector::Design::Classic);
    m_inspectorDock = new QDockWidget(tr("Inspector"), this);
    m_inspectorDock->setObjectName(QStringLiteral("inspectorDock"));
    m_inspectorDock->setWidget(m_inspector);
    m_inspectorDock->setAllowedAreas(Qt::LeftDockWidgetArea
                                     | Qt::RightDockWidgetArea);
    m_inspectorDock->setFeatures(QDockWidget::DockWidgetMovable
                                 | QDockWidget::DockWidgetFloatable
                                 | QDockWidget::DockWidgetClosable);
    addDockWidget(Qt::RightDockWidgetArea, m_inspectorDock);
    // Width hint for first launch — Qt clamps to size hints otherwise.
    // 420 matches the original splitter ratio (800 : 480 → 480 ≈ 38 %).
    m_inspectorDock->resize(420, m_inspectorDock->height());

    // Lighting: the desk's running / pending cue and the next lighting hits.
    // Off until asked for (View → Lighting panel); any side or the bottom.
    m_lightingPanel = new ui::LightingPanel(this);
    m_lightingPanel->setSnapshotProvider([this] { return buildShowSnapshot(); });
    m_lightingDock = new QDockWidget(tr("Lighting"), this);
    m_lightingDock->setObjectName(QStringLiteral("lightingDock"));
    m_lightingDock->setWidget(m_lightingPanel);
    m_lightingDock->setAllowedAreas(Qt::AllDockWidgetAreas);
    m_lightingDock->setFeatures(QDockWidget::DockWidgetMovable
                                | QDockWidget::DockWidgetFloatable
                                | QDockWidget::DockWidgetClosable);
    addDockWidget(Qt::RightDockWidgetArea, m_lightingDock);
    m_lightingDock->hide();

    m_activePanel = new ui::ActiveCuesPanel(central);
    m_activePanel->setAudioEngine(m_audioEngine.get());
    m_activePanel->hide(); // shown when something starts playing
    connect(m_activePanel, &ui::ActiveCuesPanel::runningCueIdsChanged,
            this, [this](const QSet<QUuid> &ids) {
                m_runningCueIds = ids;
                // A guest also shows what's playing on the host.
                const QSet<QUuid> shown = ids | m_hostPlaying;
                if (m_model) m_model->setRunningCueIds(shown);
                for (auto &m : m_detachedModels) if (m) m->setRunningCueIds(shown);
            });
    connect(m_activePanel, &ui::ActiveCuesPanel::peakLevelsChanged,
            this, [this](const QHash<QUuid, QPair<float, float>> &peaks) {
                if (m_model) m_model->setPeakLevels(peaks);
                for (auto &m : m_detachedModels) if (m) m->setPeakLevels(peaks);
            });

    m_transport = new ui::TransportBar(central);

    // Tab strip. New lists of every kind are added from the List menu.
    {
        auto *tabRow = new QHBoxLayout();
        tabRow->setContentsMargins(0, 0, 0, 0);
        tabRow->setSpacing(2);
        tabRow->addWidget(m_listTabs, 1);
        outer->addLayout(tabRow, 0);
    }
    outer->addWidget(m_centerStack, 1);
    outer->addWidget(m_activePanel, 0);
    outer->addWidget(m_transport, 0);

    setCentralWidget(central);

    // Through the window, not straight to the Inspector: switching the
    // Inspector's design makes a new one (setInspectorDesign).
    connect(m_cueListView, &ui::CueListView::currentCueChanged,
            this, [this](cues::Cue *cue) { if (m_inspector) m_inspector->setCue(cue); });
    connect(m_cueListView, &ui::CueListView::currentCueChanged,
            this, [this](cues::Cue *) { onSelectionChanged(); });
    wireInspector();   // what the Inspector asks the window for (MainWindowInspector.cpp)
    connect(m_cueListView, &ui::CueListView::goRequested,
            this, &MainWindow::requestLocalGo);
    connect(m_cueListView, &ui::CueListView::filesDropped, this,
            [this](const QList<QUrl> &urls, int insertRow) {
                const int created = insertCuesFromUrls(urls, insertRow);
                if (created > 0) {
                    statusBar()->showMessage(tr("Added %1 cue%2 from drop")
                        .arg(created).arg(created == 1 ? QString() : QStringLiteral("s")), 2500);
                }
            });
    connect(m_cueListView, &ui::CueListView::cueDoubleClicked,
            this, &MainWindow::openEditorFor);
    // Right-click → Insert Above/Below — drops a Memo at the chosen
    // row. Memo is the no-op cue, fastest to retype into anything else
    // via the inspector. Opening a full picker dialog feels heavy for
    // a context-menu action.
    connect(m_cueListView, &ui::CueListView::insertRequested, this,
        [this](int row) {
            auto *list = m_workspace ? m_workspace->activeCueList() : nullptr;
            if (!list) return;
            const int target = std::clamp(row, 0, list->cueCount());
            auto cue = std::make_unique<cues::MemoCue>();
            cue->setField(QStringLiteral("name"), tr("New cue"));
            cue->setField(QStringLiteral("number"), static_cast<double>(target + 1));
            m_workspace->undoStack()->push(
                new core::InsertCueCommand(list, target, std::move(cue)));
            if (m_model->rowCount() > target)
                m_cueListView->setCurrentIndex(m_model->index(target, 0));
        });
    connect(m_cueListView, &ui::CueListView::emptyAreaContextMenuRequested,
            this, &MainWindow::showCueListContextMenu);
    // Transport bar buttons trigger the rebindable QActions so they
    // share one source of truth with the keyboard shortcuts.
    connect(m_transport, &ui::TransportBar::goPressed,
            m_actGo,    &QAction::trigger);
    connect(m_transport, &ui::TransportBar::listGoPressed,
            this, &MainWindow::onListGoRequested);
    applyTransportPrefs();
    connect(m_transport, &ui::TransportBar::panicPressed,
            m_actPanic, &QAction::trigger);
    connect(m_transport, &ui::TransportBar::pausePressed,
            m_actPause, &QAction::trigger);
    connect(m_transport, &ui::TransportBar::fadeAllPressed,
            m_actFadeAll, &QAction::trigger);
    connect(m_transport, &ui::TransportBar::fadeAllHeld,
            m_actFadePause, &QAction::trigger);
    connect(m_transport, &ui::TransportBar::fadeInPressed,
            m_actFadeInResume, &QAction::trigger);
    connect(m_transport, &ui::TransportBar::goBothPressed,
            m_actGoBoth, &QAction::trigger);
    connect(m_transport, &ui::TransportBar::advancePressed, this, &MainWindow::requestAdvance);
    m_advanceTimer = new QTimer(this);
    m_advanceTimer->setInterval(100);
    connect(m_advanceTimer, &QTimer::timeout, this, &MainWindow::updateAdvance);
    m_advanceTimer->start();
    // GO Both only shows while the Matrix List page is up.
    connect(m_centerStack, &QStackedWidget::currentChanged, this, [this] { updateGoBoth(); });

    // DCA GO — the transport bar's second GO fires the Mix (DCA) list at the
    // console, wherever the operator is in the app (they don't have to be on
    // the Mix tab to advance the mix scene). MixView owns the list + link and
    // reports back its state so the button paints live / disabled.
    connect(m_transport, &ui::TransportBar::dcaGoPressed, this, [this] {
        if (m_mixView) m_mixView->fireSelected();
    });
    connect(m_mixView, &ui::MixView::mixStateChanged, this, [this] {
        if (m_transport && m_mixView)
            m_transport->setDcaGoState(m_mixView->canFireNext(),
                                       m_mixView->dcaGoTooltip());
    });
    // The Pause button reads "Resume" while everything is paused.
    connect(m_goEngine.get(), &GoEngine::pausedChanged,
            m_transport, &ui::TransportBar::setPaused);
    // …and both Pause and Fade All blink (Fade All reads "Fade In") from the
    // moment a Fade & Pause starts until the music is fading back up.
    connect(m_goEngine.get(), &GoEngine::fadePauseChanged,
            m_transport, &ui::TransportBar::setFadePaused);

    // Cross-list cue links, mix side: a DCA cue firing fires its linked
    // playback cue too (bidirectional with the GoEngine hook above).
    connect(m_mixView, &ui::MixView::mixCueFired, this,
            [this](mix::MixCue *c) { fireLinkedFor(c); });
}

void MainWindow::buildMenus()
{
    auto *file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("&New"),    QKeySequence::New,    this, &MainWindow::newShow);
    file->addAction(tr("&Open…"),  QKeySequence::Open,   this, &MainWindow::openShow);
    m_recentMenu = file->addMenu(tr("Open &Recent"));
    rebuildRecentMenu();
    file->addAction(tr("&Import QLab workspace…"), this, &MainWindow::importQLabWorkspace);
    file->addSeparator();
    m_actSave = file->addAction(tr("&Save"), QKeySequence::Save, this, [this]{ saveShow(); });
    file->addAction(tr("Save &As…"), QKeySequence::SaveAs, this, [this]{ saveShowAs(); });
    file->addAction(tr("&Close show"), QKeySequence(QStringLiteral("Ctrl+W")),
                    this, &MainWindow::closeShow);
    file->addAction(tr("Reveal in Explorer/Finder"),
                    this, &MainWindow::revealShowInFolder);
    file->addSeparator();
    file->addSeparator();
    file->addAction(tr("&Preferences…"), this, &MainWindow::showPreferences);
    file->addAction(tr("Check for &updates…"),
                    this, [this]{ checkForUpdates(true); });
    file->addSeparator();
    file->addAction(tr("E&xit"), QKeySequence::Quit, this, &QWidget::close);

    auto *edit = menuBar()->addMenu(tr("&Edit"));
    m_actUndo = edit->addAction(tr("&Undo"));
    m_actUndo->setShortcut(QKeySequence::Undo);
    m_actRedo = edit->addAction(tr("&Redo"));
    m_actRedo->setShortcut(QKeySequence::Redo);

    auto *toolsMenu = menuBar()->addMenu(tr("&Tools"));
    toolsMenu->addAction(tr("&Pre-flight…"),
                         QKeySequence(QStringLiteral("Ctrl+P")),
                         this, &MainWindow::showPreflight);
    toolsMenu->addAction(tr("&Relink missing files…"), this, &MainWindow::relinkMedia);
    toolsMenu->addAction(tr("&OSC Monitor…"),
                         QKeySequence(QStringLiteral("Ctrl+1")),
                         this, &MainWindow::showOscMonitor);
    setupCollab(toolsMenu);
    setupShowRecorder(toolsMenu);
    setupRecordings(file, toolsMenu);      // Open Recording… (MainWindowRecordings.cpp)
    {
        auto *actMenu = toolsMenu->addAction(tr("&Command menu…"), this, &MainWindow::showCommandPalette);
        m_shortcuts->registerAction(QStringLiteral("commandmenu.open"), tr("Command menu (search)"),
                                    actMenu, QKeySequence(QStringLiteral("Ctrl+K")));
    }
    toolsMenu->addAction(tr("&Keyboard shortcuts…"),
                         this, &MainWindow::showShortcutsDialog);
    toolsMenu->addAction(tr("&Patch Editor…"),
                         QKeySequence(QStringLiteral("Ctrl+Shift+P")),
                         this, &MainWindow::showPatchEditor);
    if constexpr (features::kObjectAudio) {   // parked, see core/Features.h
        toolsMenu->addAction(tr("&Speaker Patch…"),
                             this, &MainWindow::showSpeakerPatch);
    }
    toolsMenu->addAction(tr("Pro&jection Mapping…"),
                         this, &MainWindow::showProjectionMapping);
    toolsMenu->addAction(tr("S&cript follower…"),
                         QKeySequence(QStringLiteral("Ctrl+Shift+S")),
                         this, &MainWindow::showScriptWindow);
    toolsMenu->addSeparator();
    // Master switch for lighting triggers (per computer). Off = songs play
    // and keep their place but send nothing to the desk — for rehearsing
    // without the rig.
    toolsMenu->addAction(tr("Lighting &Desk…"), this,
                         [this] { if (ui::LightingDeskDialog::edit(this)) syncDeskFeedback(); });
    auto *armTriggers = toolsMenu->addAction(tr("Lighting &Triggers Armed"));
    armTriggers->setCheckable(true);
    armTriggers->setChecked(m_goEngine->triggersArmed());
    connect(armTriggers, &QAction::toggled, m_goEngine.get(), &GoEngine::setTriggersArmed);
    connect(m_goEngine.get(), &GoEngine::triggersArmedChanged, armTriggers, &QAction::setChecked);
    m_actShowMode = toolsMenu->addAction(tr("&Show Mode (locked)"));
    m_actShowMode->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+L")));
    m_actShowMode->setCheckable(true);
    connect(m_actShowMode, &QAction::triggered, this, &MainWindow::toggleShowMode);

    auto *editMenuExt = menuBar()->actions().value(1) ? menuBar()->actions().at(1)->menu() : nullptr;
    if (editMenuExt) {
        editMenuExt->addSeparator();
        editMenuExt->addAction(tr("&Find / Replace…"),
                               QKeySequence(QStringLiteral("Ctrl+F")), this, [this] {
            ui::FindReplaceDialog dlg(m_workspace.get(), this);
            dlg.exec();
        });
        editMenuExt->addAction(tr("Renumber selection…"), this,
                               &MainWindow::renumberSelection);
    }

    auto *viewMenu = menuBar()->addMenu(tr("&View"));
    auto *themeMenu = viewMenu->addMenu(tr("&Theme"));
    themeMenu->addAction(tr("&Dark"),  this, [this]{ applyTheme(QStringLiteral("quewi-dark")); });
    themeMenu->addAction(tr("&Light"), this, [this]{ applyTheme(QStringLiteral("quewi-light")); });
    themeMenu->addAction(tr("&High contrast"),
                         this, [this]{ applyTheme(QStringLiteral("quewi-highcontrast")); });
    themeMenu->addSeparator();
    themeMenu->addAction(tr("&Midnight"),
                         this, [this]{ applyTheme(QStringLiteral("quewi-midnight")); });
    themeMenu->addAction(tr("&Forest"),
                         this, [this]{ applyTheme(QStringLiteral("quewi-forest")); });
    themeMenu->addAction(tr("&Synthwave"),
                         this, [this]{ applyTheme(QStringLiteral("quewi-synthwave")); });
    themeMenu->addAction(tr("&Coffee"),
                         this, [this]{ applyTheme(QStringLiteral("quewi-coffee")); });

    viewMenu->addSeparator();
    // QDockWidget gives us a ready-made toggleViewAction whose checked
    // state mirrors visibility — wire it in directly so the menu and
    // the dock's own close button stay in sync.
    if (m_inspectorDock) {
        auto *insp = m_inspectorDock->toggleViewAction();
        insp->setText(tr("&Inspector panel"));
        insp->setShortcut(QKeySequence(QStringLiteral("Ctrl+I")));
        viewMenu->addAction(insp);
        setupInspectorDesignMenu(viewMenu);   // Inspector Design → Classic / New
    }
    if (m_lightingDock) {
        auto *light = m_lightingDock->toggleViewAction();
        light->setText(tr("&Lighting panel"));
        viewMenu->addAction(light);
    }
    if (m_activePanel) {
        // Same switch as the ACTIVE strip's own "Waveform" button.
        auto *wave = viewMenu->addAction(tr("&Waveforms in Active Strip"));
        wave->setCheckable(true);
        wave->setChecked(m_activePanel->waveformMode());
        connect(wave, &QAction::toggled, m_activePanel, &ui::ActiveCuesPanel::setWaveformMode);
        connect(m_activePanel, &ui::ActiveCuesPanel::waveformModeChanged, wave, &QAction::setChecked);
    }
    setupPeople(viewMenu);   // Edit History dock + the name chip (MainWindowPeople.cpp)
    viewMenu->addAction(tr("&Reset panel layout"), this,
                       &MainWindow::resetLayout);
    viewMenu->addSeparator();
    // The soundboard is its own tab now (not a center-stack mode toggle).
    // This jumps to it, creating it if the show doesn't have one yet.
    viewMenu->addAction(tr("&Soundboard"),
                        QKeySequence(QStringLiteral("Ctrl+Shift+C")),
                        this, &MainWindow::addSoundboardTab);
    viewMenu->addAction(tr("&Mix (DCA) grid"),
                        QKeySequence(QStringLiteral("Ctrl+Shift+M")),
                        this, &MainWindow::addMixListTab);
    viewMenu->addAction(tr("Matri&x List (sound + lights)"),
                        this, &MainWindow::addMatrixListTab);

    auto *listMenu = menuBar()->addMenu(tr("&List"));
    // Every kind of list is added from here (the tab strip's old "+" moved in).
    listMenu->addAction(tr("&New cue list…"),    this, &MainWindow::addCueListTab);
    // One soundboard per show — it holds multiple switchable layers instead
    // of multiple boards. This opens it (creating it on first use).
    listMenu->addAction(tr("&Soundboard"),       this, &MainWindow::addSoundboardTab);
    listMenu->addAction(tr("&Mix (DCA) list"),   this, &MainWindow::addMixListTab);
    listMenu->addAction(tr("Ma&trix List (sound + lights)"), this, &MainWindow::addMatrixListTab);
    listMenu->addSeparator();
    listMenu->addAction(tr("&Rename current…"),  this, &MainWindow::renameCueListTab);
    listMenu->addAction(tr("&Remove current"),   this, &MainWindow::removeCueListTab);

    auto *cueMenu = menuBar()->addMenu(tr("&Cue"));
    cueMenu->addAction(tr("New &Memo"),       QKeySequence(Qt::Key_M), this, &MainWindow::insertMemoCue);
    cueMenu->addAction(tr("New &OSC"),        QKeySequence(Qt::Key_O), this, &MainWindow::insertOscCue);
    cueMenu->addAction(tr("New &Audio"),      QKeySequence(Qt::Key_A), this, &MainWindow::insertAudioCue);
    cueMenu->addAction(tr("New &Fade"),       QKeySequence(Qt::Key_F), this, &MainWindow::insertFadeCue);
    cueMenu->addAction(tr("New &Light"),      QKeySequence(Qt::Key_L), this, &MainWindow::insertLightCue);
    cueMenu->addAction(tr("New Light Fa&de"), QKeySequence(QStringLiteral("Shift+L")), this, &MainWindow::insertLightFadeCue);
    cueMenu->addAction(tr("New &Video"),      QKeySequence(Qt::Key_V), this, &MainWindow::insertVideoCue);
    cueMenu->addAction(tr("New &Image"),      QKeySequence(Qt::Key_I), this, &MainWindow::insertImageCue);
    cueMenu->addAction(tr("New &Text"),       QKeySequence(Qt::Key_T), this, &MainWindow::insertTextCue);
    cueMenu->addSeparator();
    cueMenu->addAction(tr("New &Wait"),  QKeySequence(Qt::Key_W),                       this, &MainWindow::insertWaitCue);
    cueMenu->addAction(tr("New S&tart"), QKeySequence(QStringLiteral("Shift+S")),       this, &MainWindow::insertStartCue);
    cueMenu->addAction(tr("New Sto&p"),  QKeySequence(QStringLiteral("Shift+X")),       this, &MainWindow::insertStopCue);
    cueMenu->addAction(tr("New &Goto"),  QKeySequence(QStringLiteral("Shift+G")),       this, &MainWindow::insertGotoCue);
    cueMenu->addAction(tr("New Pa&use"), this, &MainWindow::insertPauseCue);
    cueMenu->addAction(tr("New &Load"),  this, &MainWindow::insertLoadCue);
    cueMenu->addAction(tr("New Re&set"), this, &MainWindow::insertResetCue);
    cueMenu->addAction(tr("New Devam&p"), this, &MainWindow::insertDevampCue);
    cueMenu->addAction(tr("New Gr&oup"), QKeySequence(QStringLiteral("Ctrl+G")),        this, &MainWindow::insertGroupCue);
    cueMenu->addAction(tr("New &MIDI"),  QKeySequence(QStringLiteral("Shift+M")),       this, &MainWindow::insertMidiCue);
    // Ctrl+Alt+M: Ctrl+Shift+M is View → Mix grid, and two actions on one key
    // cancel each other out — neither used to work.
    cueMenu->addAction(tr("New M&SC"),   QKeySequence(QStringLiteral("Ctrl+Alt+M")),    this, &MainWindow::insertMscCue);
    cueMenu->addSeparator();
    cueMenu->addAction(tr("&Edit Video…"), this, [this] {
        auto *vc = qobject_cast<video::VideoCue *>(m_cueListView ? m_cueListView->currentCue() : nullptr);
        if (vc) openVideoEditor(vc);
        else statusBar()->showMessage(tr("Select a video cue to edit"), 2500);
    });
    cueMenu->addAction(tr("Con&vert Video ↔ Audio"), this, [this] {
        convertCue(m_cueListView ? m_cueListView->currentCue() : nullptr);
    });
    cueMenu->addAction(tr("Import from &URL…"),
                       QKeySequence(QStringLiteral("Ctrl+U")),
                       this, &MainWindow::showMediaImport);
    cueMenu->addSeparator();
    cueMenu->addAction(tr("Toggle &Arm"), QKeySequence(Qt::Key_E),
                       this, &MainWindow::toggleArmSelectedCue);
    {
        QAction *del = cueMenu->addAction(tr("&Delete"), QKeySequence::Delete, this, &MainWindow::deleteSelectedCue);
#ifdef Q_OS_MACOS
        // A MacBook's "delete" key is Backspace (forward Delete is fn+delete),
        // so Backspace deletes cues too, as it does in Finder and QLab.
        del->setShortcuts({QKeySequence(QKeySequence::Delete), QKeySequence(Qt::Key_Backspace)});
#else
        Q_UNUSED(del);
#endif
    }

    // The bare-letter cue keys (M, A, F, W, E…), Delete and friends act on the
    // cue list, so they're live only while the cue list has focus. Window-wide,
    // typing on the Mix or Soundboard page created cues in (or toggled arm on,
    // or deleted rows from) the hidden set list, and Delete in the mix grid
    // collided with the grid's own Delete so neither worked. The menu items
    // themselves still work from anywhere with the mouse.
    for (QAction *a : cueMenu->actions()) {
        if (a->shortcut().isEmpty()) continue;
        if (a->shortcut() == QKeySequence(QStringLiteral("Ctrl+U"))) continue;  // import: anywhere
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        m_cueListView->addAction(a);
    }

    auto *helpMenu = menuBar()->addMenu(tr("&Help"));
    helpMenu->addAction(tr("&Keyboard shortcuts…"),
                        this, &MainWindow::showShortcutsDialog);
    helpMenu->addAction(tr("&Notifications…"),
                        this, &MainWindow::showNotifications);
    helpMenu->addSeparator();
    helpMenu->addAction(tr("What's &new…"), this, [this] {
        ui::WhatsNewDialog dlg(this);
        dlg.exec();
    });
    helpMenu->addAction(tr("&Report a bug…"),
                        this, &MainWindow::reportBug);
    // One-click access to the update step-logs (update-client.log /
    // update-helper.log / update-install.log) so a failed auto-update can be
    // diagnosed without hunting through %APPDATA%.
    helpMenu->addAction(tr("Open &update logs…"), this, [this] {
        const QString dir = QStandardPaths::writableLocation(
            QStandardPaths::AppDataLocation);
        if (dir.isEmpty()) return;
        QDir().mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    helpMenu->addSeparator();
    helpMenu->addAction(tr("&About quewi…"),
                        QKeySequence(QStringLiteral("Ctrl+?")),
                        this, &MainWindow::showAbout);
}

void MainWindow::resetWorkspace()
{
    // Cancel any pending GO follows / object-audio trajectories / live voices
    // that reference cues in the OUTGOING workspace before it (and all its
    // cues) are destroyed below — otherwise the GoEngine is left holding raw
    // Cue* pointers into freed memory until its next workspace is set.
    if (m_goEngine) m_goEngine->cancelAll(0.0);
    closeDetachedWindows();
    // Link markers are keyed by cue id, and reopening a show brings the same
    // ids back — a stale one would swallow a real fire in the new session.
    m_pendingLinkFires.clear();
    m_workspace = std::make_unique<core::Workspace>();
    m_workspace->setName(tr("Untitled Show"));
    auto list = std::make_unique<core::CueList>(tr("Main"));
    m_workspace->addCueList(std::move(list));
    // Adding the default list trips the non-undoable-edit flag; a brand-new
    // show with nothing in it is not "unsaved".
    m_workspace->markClean();

    m_model = std::make_unique<core::CueListModel>();
    rebindModel();

    m_inspector->setWorkspace(m_workspace.get());
    m_inspector->setAudioEngine(m_audioEngine.get());
    m_inspector->setVideoEngine(m_videoEngine.get());
    m_inspector->setMidiEngine(m_midiEngine.get());
    if (m_activePanel) m_activePanel->setWorkspace(m_workspace.get());
    if (m_goEngine)    m_goEngine->setWorkspace(m_workspace.get());
    rebuildListTabs();
    // Show the active set list (not whatever page the last show had up — a
    // mix page used to stay up empty) and point the Inspector/NEXT at its
    // selection; setWorkspace above had just cleared the Inspector while row
    // 0 was highlighted.
    selectListTab(m_workspace->activeCueList());
    connect(m_workspace->undoStack(), &QUndoStack::indexChanged,
            this, [this](int){ scheduleJournal(); refreshListGoStates(); });
    // Edits that bypass the undo stack (soundboard, mix grid, channels, list
    // tabs…) must reach the crash journal too — they never used to.
    connect(m_workspace.get(), &core::Workspace::contentModified,
            this, [this]{ scheduleJournal(); refreshListGoStates(); });

    if (m_actUndo) m_actUndo->disconnect();
    if (m_actRedo) m_actRedo->disconnect();
    auto *stack = m_workspace->undoStack();
    connect(m_actUndo, &QAction::triggered, stack, &QUndoStack::undo);
    connect(m_actRedo, &QAction::triggered, stack, &QUndoStack::redo);
    m_actUndo->setEnabled(stack->canUndo() && !m_showMode);
    m_actRedo->setEnabled(stack->canRedo() && !m_showMode);
    // Undo/Redo stay locked in Show Mode even when the stack changes.
    connect(stack, &QUndoStack::canUndoChanged, m_actUndo,
            [this](bool can) { m_actUndo->setEnabled(can && !m_showMode); });
    connect(stack, &QUndoStack::canRedoChanged, m_actRedo,
            [this](bool can) { m_actRedo->setEnabled(can && !m_showMode); });
    connect(m_workspace.get(), &core::Workspace::dirtyChanged, this, &MainWindow::updateTitle);
    // Re-sync the tab strip when the cue-list ORDER changes (e.g. undoing a
    // drag-reorder). Queued so it never mutates the tab bar mid-signal.
    connect(m_workspace.get(), &core::Workspace::cueListsChanged, this,
            [this]{ rebuildListTabs(); }, Qt::QueuedConnection);

    m_currentPath.clear();
    updateTitle();
    onSelectionChanged();
    wireOscNotifications();
    collabWorkspaceSwapped();
}

void MainWindow::rebindModel()
{
    m_listStandby.clear();   // a different show: every list starts on its first cue
    auto *list = m_workspace->activeCueList();
    m_model->setCueList(list);
    m_cueListView->setWorkspace(m_workspace.get());
    m_cueListView->setModel(m_model.get());
    if (m_cartView) {
        m_cartView->setWorkspace(m_workspace.get());
        m_cartView->setGoEngine(m_goEngine.get());
    }
    if (m_mixView) m_mixView->setWorkspace(m_workspace.get());
    if (m_matrixView) {
        m_matrixView->setWorkspace(m_workspace.get());
        if (m_centerStack && m_centerStack->currentWidget() == m_matrixView)
            m_centerStack->setCurrentIndex(0);
        // A Matrix List holds no cues: never let it be the GO context (a
        // show whose first tab is one would otherwise GO on nothing).
        if (list && list->kind() == core::CueList::Kind::Matrix) {
            if (auto *src = ui::matrixSourceList(m_workspace.get(), list)) {
                m_workspace->setActiveCueList(src);
                m_model->setCueList(src);
            }
        }
    }
    syncMatrixWatch();
    if (m_model->rowCount() > 0)
        m_cueListView->setCurrentIndex(m_model->index(0, 0));
}

bool MainWindow::maybeSaveChanges()
{
    if (!m_workspace || !m_workspace->isDirty()) return true;
    const auto button = QMessageBox::question(this, tr("Save changes?"),
        tr("The current show has unsaved changes. Save before closing?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (button == QMessageBox::Cancel)  return false;
    if (button == QMessageBox::Discard) return true;
    return saveShow();
}

void MainWindow::newShow()
{
    if (collabGuestRefusesSwap()) return;
    if (!maybeSaveChanges()) return;
    resetWorkspace();
}

void MainWindow::openShow()
{
    if (collabGuestRefusesSwap()) return;
    if (!maybeSaveChanges()) return;
    const auto path = QFileDialog::getOpenFileName(this, tr("Open show"),
        QString(), tr("quewi shows (*.quewi);;All files (*.*)"));
    if (path.isEmpty()) return;
    loadShowFromPath(path);
}

bool MainWindow::loadShowFromPath(const QString &path)
{
    if (collabGuestRefusesSwap()) return false;
    if (!license::stillValid()) {
        statusBar()->showMessage(tr("quewi needs a valid trial key. Restart quewi to enter one."), 6000);
        return false;
    }
    auto fresh = std::make_unique<core::Workspace>();
    if (!show::ShowFile::load(path, *fresh)) {
        QMessageBox::warning(this, tr("Open failed"), show::ShowFile::lastError());
        return false;
    }
    if (const auto warn = show::ShowFile::lastWarning(); !warn.isEmpty()) {
        ui::Notifications::instance().post(
            ui::Notifications::Level::Warn,
            QStringLiteral("Show file"), warn);
    }
    installWorkspace(std::move(fresh));
    m_currentPath = path;
    updateTitle();
    onSelectionChanged();
    noteRecentFile(path);
    prewarmAudioCues();
    wireOscNotifications();
    collabWorkspaceSwapped();
    if (const auto missing = core::missingMedia(m_workspace.get()); missing.count > 0)
        statusBar()->showMessage(tr("Opened %1 — %n file(s) can't be found on this computer. "
                                    "Tools → Relink missing files… finds them in a folder.", nullptr,
                                    int(missing.paths.size())).arg(path), 15000);
    else
        statusBar()->showMessage(tr("Opened %1").arg(path), 3000);

    // Preferences → Show Mode → "Enter Show Mode automatically when
    // opening a show". Honoured here (previously written but never
    // read). Only auto-enter if not already in Show Mode and a show
    // actually loaded.
    {
        QSettings autoSettings(QStringLiteral("ServeGaming"),
                               QStringLiteral("quewi"));
        if (!m_showMode
            && autoSettings.value(QStringLiteral("showmode/autoEnterOnOpen"),
                                  false).toBool()) {
            m_showMode = true;
            if (m_actShowMode) {
                QSignalBlocker blocker(m_actShowMode);
                m_actShowMode->setChecked(true);
            }
            applyShowMode();
        }
    }
    return true;
}

void MainWindow::installWorkspace(std::unique_ptr<core::Workspace> fresh)
{
    // Stop pending follows / trajectories / voices that point at the outgoing
    // workspace's cues before it's replaced (and freed) — see resetWorkspace().
    if (m_goEngine) m_goEngine->cancelAll(0.0);
    closeDetachedWindows();
    m_pendingLinkFires.clear();
    m_workspace = std::move(fresh);
    m_model = std::make_unique<core::CueListModel>();
    rebindModel();
    m_inspector->setWorkspace(m_workspace.get());
    m_inspector->setAudioEngine(m_audioEngine.get());
    m_inspector->setVideoEngine(m_videoEngine.get());
    m_inspector->setMidiEngine(m_midiEngine.get());
    if (m_activePanel) m_activePanel->setWorkspace(m_workspace.get());
    if (m_goEngine)    m_goEngine->setWorkspace(m_workspace.get());
    rebuildListTabs();
    // Show the active set list (not whatever page the last show had up — a
    // mix page used to stay up empty) and point the Inspector/NEXT at its
    // selection; setWorkspace above had just cleared the Inspector while row
    // 0 was highlighted.
    selectListTab(m_workspace->activeCueList());
    connect(m_workspace->undoStack(), &QUndoStack::indexChanged,
            this, [this](int){ scheduleJournal(); refreshListGoStates(); });
    // Edits that bypass the undo stack (soundboard, mix grid, channels, list
    // tabs…) must reach the crash journal too — they never used to.
    connect(m_workspace.get(), &core::Workspace::contentModified,
            this, [this]{ scheduleJournal(); });

    if (m_actUndo) m_actUndo->disconnect();
    if (m_actRedo) m_actRedo->disconnect();
    auto *stack = m_workspace->undoStack();
    connect(m_actUndo, &QAction::triggered, stack, &QUndoStack::undo);
    connect(m_actRedo, &QAction::triggered, stack, &QUndoStack::redo);
    m_actUndo->setEnabled(stack->canUndo() && !m_showMode);
    m_actRedo->setEnabled(stack->canRedo() && !m_showMode);
    // Undo/Redo stay locked in Show Mode even when the stack changes.
    connect(stack, &QUndoStack::canUndoChanged, m_actUndo,
            [this](bool can) { m_actUndo->setEnabled(can && !m_showMode); });
    connect(stack, &QUndoStack::canRedoChanged, m_actRedo,
            [this](bool can) { m_actRedo->setEnabled(can && !m_showMode); });
    connect(m_workspace.get(), &core::Workspace::dirtyChanged, this, &MainWindow::updateTitle);
    // Re-sync the tab strip when the cue-list ORDER changes (e.g. undoing a
    // drag-reorder). Queued so it never mutates the tab bar mid-signal.
    connect(m_workspace.get(), &core::Workspace::cueListsChanged, this,
            [this]{ rebuildListTabs(); }, Qt::QueuedConnection);
    wireOscNotifications();
}

void MainWindow::reportBug()
{
    const QString tmpl = QStringLiteral(
        "**What happened?**\n"
        "<!-- Steps to reproduce, expected vs. actual behaviour -->\n\n"
        "**Show file**\n"
        "<!-- If relevant, attach the .quewi file or a minimal repro -->\n\n"
        "**Logs**\n"
        "<!-- Paste contents of %TEMP%/quewi-debug.log if a crash was captured -->\n\n"
        "---\n"
        "- quewi: v%1\n"
        "- OS: %2 %3 (%4)\n"
        "- Qt runtime: %5\n"
        "- Locale: %6\n")
        .arg(QStringLiteral(QUEWI_VERSION),
             QSysInfo::productType(),
             QSysInfo::productVersion(),
             QSysInfo::currentCpuArchitecture(),
             QString::fromLatin1(qVersion()),
             QLocale().name());

    QUrl url(QStringLiteral("https://github.com/ServeGaming/quewi/issues/new"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("title"),
                   QStringLiteral("[bug] "));
    q.addQueryItem(QStringLiteral("body"), tmpl);
    q.addQueryItem(QStringLiteral("labels"), QStringLiteral("bug"));
    url.setQuery(q);
    QDesktopServices::openUrl(url);
}

void MainWindow::prewarmAudioCues()
{
    if (!m_workspace) return;
    const qint64 budget = audioMemoryBudgetBytes();
    qint64 used = 0;
    int    skipped = 0;
    QString firstSkippedName;
    for (const auto &list : m_workspace->cueLists()) {
        if (!list) continue;
        const int n = list->cueCount();
        for (int i = 0; i < n; ++i) {
            // Audio cues, and video cues' soundtracks (else the first GO of a
            // video plays silently while its sound is still decoding).
            auto *ac = video::VideoCue::audioOf(list->cueAt(i));
            if (!ac) continue;
            // Estimate residency cheaply from file size on disk. Real
            // bytesUsed is 4× int16 / 2× int24 (decoded float32), but
            // disk size is a useful upper-bound proxy that doesn't
            // require touching the audio decoder. Once a file is
            // actually decoded its bytesUsed() is authoritative.
            const QString p = ac->filePath();
            if (p.isEmpty()) continue;
            qint64 estimate = ac->audioFile() ? ac->audioFile()->bytesUsed() : 0;
            if (estimate <= 0) {
                const QFileInfo fi(p);
                if (fi.exists()) {
                    // Compressed (mp3/aac/ogg) decompresses ~10×; PCM ~1×.
                    // Pick a generous 8× to err on the safe side. A video
                    // file is mostly picture, so its size alone already
                    // over-estimates the decoded soundtrack.
                    estimate = video::CueConvert::isVideoFile(p) ? fi.size() : fi.size() * 8;
                }
            }
            if (used + estimate > budget) {
                ++skipped;
                if (firstSkippedName.isEmpty())
                    firstSkippedName = ac->name().isEmpty() ? QFileInfo(p).fileName()
                                                            : ac->name();
                continue;
            }
            ac->prepare();
            // Surface decode failures in the Notifications inbox so a
            // file that won't play (unsupported codec, corrupt
            // download) is a clear message instead of a silent
            // mystery — the operator otherwise has no idea why GO
            // produced no sound.
            if (auto f = ac->audioFile()) {
                const QString fileName = QFileInfo(p).fileName();
                connect(f.get(), &audio::AudioFile::stateChanged, this,
                    [fileName](audio::AudioFile::State st) {
                        if (st == audio::AudioFile::State::Failed) {
                            ui::Notifications::instance().post(
                                ui::Notifications::Level::Error,
                                tr("Audio decode failed"),
                                tr("Couldn't decode \"%1\". Its format may be "
                                   "unsupported, or the file may be corrupt or "
                                   "incomplete.").arg(fileName));
                        }
                    }, Qt::UniqueConnection);
            }
            used += estimate;
        }
    }
    if (skipped > 0) {
        ui::Notifications::instance().post(
            ui::Notifications::Level::Warn,
            tr("Audio memory budget"),
            tr("%1 cue%2 left un-prewarmed (would exceed %3 MB cap; "
               "first: %4). They'll decode lazily on GO. Raise the "
               "cap in Preferences → Audio if your show fits.")
                .arg(skipped)
                .arg(skipped == 1 ? QString() : QStringLiteral("s"))
                .arg(budget / (1024 * 1024))
                .arg(firstSkippedName));
    }
    refreshMemReadout();
}

qint64 MainWindow::currentAudioMemoryBytes() const
{
    if (!m_workspace) return 0;
    qint64 total = 0;
    for (const auto &list : m_workspace->cueLists()) {
        if (!list) continue;
        const int n = list->cueCount();
        for (int i = 0; i < n; ++i) {
            if (auto *ac = qobject_cast<audio::AudioCue *>(list->cueAt(i))) {
                if (auto file = ac->audioFile())
                    total += file->bytesUsed();
            }
        }
    }
    return total;
}

qint64 MainWindow::audioMemoryBudgetBytes() const
{
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    const int mb = s.value(QStringLiteral("audio/memoryBudgetMB"), 512).toInt();
    return qint64(mb) * 1024 * 1024;
}

void MainWindow::refreshMemReadout()
{
    if (!m_memLabel) return;
    const qint64 used   = currentAudioMemoryBytes();
    const qint64 budget = audioMemoryBudgetBytes();
    const int usedMB    = int(used / (1024 * 1024));
    const int budgetMB  = int(budget / (1024 * 1024));
    const int voices    = m_audioEngine ? m_audioEngine->activeVoiceCount() : 0;
    m_memLabel->setText(tr("Audio: %1 / %2 MB · %3 voice%4")
        .arg(usedMB).arg(budgetMB).arg(voices)
        .arg(voices == 1 ? QString() : QStringLiteral("s")));
    // Tooltip explains what each number means so the operator can
    // tell the difference between "decoded files in RAM" (mostly
    // static) and "voices currently mixing" (rises with each fire,
    // should fall back to 0 after PANIC).
    m_memLabel->setToolTip(tr(
        "Decoded audio in RAM: %1 MB of %2 MB cap.\n"
        "Active voices: %3 — should fall to 0 within ~50 ms of PANIC.")
        .arg(usedMB).arg(budgetMB).arg(voices));
    // Warn-tinted when within 10% of the cap, red over.
    const float frac = budget > 0 ? float(used) / float(budget) : 0.f;
    const auto &tkM = ui::Theme::tokens();
    QString colour = tkM.ink40.name();
    if (frac >= 1.0f)      colour = tkM.err.name();
    else if (frac >= 0.9f) colour = tkM.warn.name();
    m_memLabel->setStyleSheet(QStringLiteral("color:%1; padding:2px 8px;").arg(colour));
}

bool MainWindow::saveTo(const QString &path)
{
    if (!license::stillValid()) {
        statusBar()->showMessage(tr("quewi needs a valid trial key. Restart quewi to enter one."), 6000);
        return false;
    }
    if (!show::ShowFile::save(path, *m_workspace)) {
        QMessageBox::warning(this, tr("Save failed"), show::ShowFile::lastError());
        return false;
    }
    m_workspace->markClean();
    m_currentPath = path;
    updateTitle();
    noteRecentFile(path);
    statusBar()->showMessage(tr("Saved %1").arg(path), 3000);
    clearJournal();
    return true;
}

bool MainWindow::saveShow()
{
    // A guest's Save saves the show on the host (Save As still makes a copy here).
    if (collabGuestJoined()) {
        m_collabGuest->requestSave();
        statusBar()->showMessage(tr("Asked the host to save"), 3000);
        return true;
    }
    if (m_currentPath.isEmpty()) return saveShowAs();
    return saveTo(m_currentPath);
}

bool MainWindow::saveShowAs()
{
    auto path = QFileDialog::getSaveFileName(this, tr("Save show as"),
        m_currentPath, tr("quewi shows (*.quewi);;All files (*.*)"));
    if (path.isEmpty()) return false;
    if (!path.endsWith(QStringLiteral(".quewi"), Qt::CaseInsensitive))
        path += QStringLiteral(".quewi");
    return saveTo(path);
}

void MainWindow::applyTheme(const QString &name)
{
    const auto qss = ui::Theme::load(name);
    if (qss.isEmpty()) return;
    // setStyleSheet() re-polishes every visible widget on the GUI
    // thread — choppy on a dense show. Suppress paints during the
    // swap so the user sees one clean redraw rather than widgets
    // rebuilding piecemeal.
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    setUpdatesEnabled(false);
    qApp->setStyleSheet(qss);
    setUpdatesEnabled(true);
    update();
    QGuiApplication::restoreOverrideCursor();
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    s.setValue(QStringLiteral("ui/theme"), name);
    s.setValue(QStringLiteral("theme/name"), name);  // canonical key
}

void MainWindow::closeShow()
{
    if (collabGuestRefusesSwap()) return;
    if (!maybeSaveChanges()) return;
    resetWorkspace();
    rebindModel();
    m_currentPath.clear();
    setWindowTitle(QStringLiteral("quewi"));
    if (m_activePanel) m_activePanel->setWorkspace(m_workspace.get());
}

void MainWindow::revealShowInFolder()
{
    if (m_currentPath.isEmpty()) {
        QMessageBox::information(this, tr("Reveal show"),
            tr("No show file open yet. Save the show first."));
        return;
    }
    const QString dir = QFileInfo(m_currentPath).absolutePath();
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void MainWindow::showPreferencesPage(const QString &page)
{
    ui::PreferencesDialog dlg(m_audioEngine.get(), m_midiInput.get(), this);
    if (!page.isEmpty()) dlg.showPage(page);
    connect(&dlg, &ui::PreferencesDialog::themeChanged,
            this, &MainWindow::applyTheme);
    connect(&dlg, &ui::PreferencesDialog::rowDensityChanged, this,
            [this](const QString &) {
                // Re-apply current theme so any density-driven QSS
                // tweaks repolish. Cue row delegate respects the
                // density setting on next view rebuild.
                QSettings s(QStringLiteral("ServeGaming"),
                            QStringLiteral("quewi"));
                applyTheme(s.value(QStringLiteral("theme/name"),
                                   QStringLiteral("quewi-dark")).toString());
            });
    connect(&dlg, &ui::PreferencesDialog::transportButtonsChanged,
            this, &MainWindow::applyTransportPrefs);
    connect(&dlg, &ui::PreferencesDialog::cueListColumnsChanged,
            this, [this] { if (m_cueListView) m_cueListView->applyColumnVisibility(); });

    // Re-bind the OSC listener if the port changed, so a port edit applies
    // without a restart (and the operator sees which port it landed on).
    const auto oscPortBefore = QSettings(QStringLiteral("ServeGaming"),
        QStringLiteral("quewi")).value(QStringLiteral("osc/udpPort"), 53535).toUInt();
    dlg.exec();
    const auto oscPortAfter = QSettings(QStringLiteral("ServeGaming"),
        QStringLiteral("quewi")).value(QStringLiteral("osc/udpPort"), 53535).toUInt();
    if (oscPortAfter != oscPortBefore) bindOscListener();
}

void MainWindow::showPatchEditor()
{
    if (!m_workspace || !m_workspace->patches()) return;
    ui::PatchEditorDialog dlg(m_workspace->patches(), this);
    dlg.exec();
}

void MainWindow::showSpeakerPatch()
{
    if (!m_workspace || !m_workspace->patches()) return;
    ui::SpeakerPatchDialog dlg(m_workspace->patches(), this);
    dlg.exec();
}

void MainWindow::showProjectionMapping()
{
    if (!m_videoEngine) return;
    ui::ProjectionMappingDialog dlg(m_videoEngine.get(), this);
    dlg.exec();
}

void MainWindow::showOscMonitor()
{
    if (!m_oscMonitor) {
        // Independent top-level window — outlives any single show, but
        // parented to MainWindow (with the Window flag so it still
        // floats free) so it's destroyed with the app instead of
        // leaking for the process lifetime.
        m_oscMonitor = new ui::OscMonitor(m_oscEngine.get(), this);
        m_oscMonitor->setWindowFlag(Qt::Window);
        m_oscMonitor->setAttribute(Qt::WA_DeleteOnClose, false);
    }
    m_oscMonitor->show();
    m_oscMonitor->raise();
    m_oscMonitor->activateWindow();
}

void MainWindow::showScriptWindow()
{
    if (!m_scriptWindow) {
        // Parented to MainWindow (Window flag keeps it free-floating)
        // so it's cleaned up with the app rather than leaking.
        m_scriptWindow = new ui::ScriptWindow(this);
        m_scriptWindow->setWindowFlag(Qt::Window);
        m_scriptWindow->setAttribute(Qt::WA_DeleteOnClose, false);
        m_scriptWindow->setWorkspace(m_workspace.get());
        m_scriptWindow->setGoEngine(m_goEngine.get());
        // Keep the selected cue in sync so click-to-bind works.
        if (m_cueListView) {
            connect(m_cueListView, &ui::CueListView::currentCueChanged,
                    this, [this](cues::Cue *cue) {
                        if (m_scriptWindow)
                            m_scriptWindow->setSelectedCue(cue ? cue->id() : QUuid());
                    });
        }
    }
    // After resetWorkspace the m_workspace pointer is fresh — re-bind.
    m_scriptWindow->setWorkspace(m_workspace.get());
    m_scriptWindow->setGoEngine(m_goEngine.get());
    m_scriptWindow->show();
    m_scriptWindow->raise();
    m_scriptWindow->activateWindow();
}

void MainWindow::insertCueOfType(std::unique_ptr<cues::Cue> cue,
                                 const QString &name)
{
    auto *list = m_workspace ? m_workspace->activeCueList() : nullptr;
    if (!list || !cue) return;
    const auto idx = m_cueListView->currentIndex();
    const int insertRow = idx.isValid() ? idx.row() + 1 : list->cueCount();
    cue->setField(QStringLiteral("name"), name);
    cue->setField(QStringLiteral("number"), static_cast<double>(insertRow + 1));
    m_workspace->undoStack()->push(
        new core::InsertCueCommand(list, insertRow, std::move(cue)));
    if (m_model->rowCount() > insertRow)
        m_cueListView->setCurrentIndex(m_model->index(insertRow, 0));
}

void MainWindow::populateNewCueMenu(QMenu *menu)
{
    // Each action clears the current index first so the new cue appends at
    // the END of the list (the user right-clicked empty space below the
    // cues), then runs the same insert slot the menu bar uses.
    auto add = [this, menu](const QString &label, void (MainWindow::*slot)()) {
        menu->addAction(label, this, [this, slot]{
            m_cueListView->setCurrentIndex(QModelIndex());
            (this->*slot)();
        });
    };
    add(tr("Memo"),       &MainWindow::insertMemoCue);
    add(tr("OSC"),        &MainWindow::insertOscCue);
    add(tr("Audio"),      &MainWindow::insertAudioCue);
    add(tr("Fade"),       &MainWindow::insertFadeCue);
    add(tr("Light"),      &MainWindow::insertLightCue);
    add(tr("Light Fade"), &MainWindow::insertLightFadeCue);
    add(tr("Video"),      &MainWindow::insertVideoCue);
    add(tr("Image"),      &MainWindow::insertImageCue);
    add(tr("Text"),       &MainWindow::insertTextCue);
    menu->addSeparator();
    add(tr("Wait"),       &MainWindow::insertWaitCue);
    add(tr("Start"),      &MainWindow::insertStartCue);
    add(tr("Stop"),       &MainWindow::insertStopCue);
    add(tr("Goto"),       &MainWindow::insertGotoCue);
    add(tr("Pause"),      &MainWindow::insertPauseCue);
    add(tr("Load"),       &MainWindow::insertLoadCue);
    add(tr("Reset"),      &MainWindow::insertResetCue);
    add(tr("Devamp"),     &MainWindow::insertDevampCue);
    add(tr("Group"),      &MainWindow::insertGroupCue);
    add(tr("MIDI"),       &MainWindow::insertMidiCue);
    add(tr("MSC"),        &MainWindow::insertMscCue);
}

void MainWindow::showCueListContextMenu(const QPoint &globalPos)
{
    QMenu menu(this);

    auto *newMenu = menu.addMenu(tr("New Cue"));
    populateNewCueMenu(newMenu);

    menu.addSeparator();
    auto *pasteAct = menu.addAction(tr("Paste"), this,
        [this]{ m_cueListView->pasteCuesAtEnd(); });
    pasteAct->setEnabled(m_cueListView->canPasteCues());
    menu.addAction(tr("Import from URL…"), this, &MainWindow::showMediaImport);

    menu.addSeparator();
    menu.addAction(tr("Preferences…"), this, &MainWindow::showPreferences);

    menu.exec(globalPos);
}

// Each New-<type> menu action is a one-liner over insertCueOfType.
// The GoEngine switches behaviour by cue subclass at fire time, so
// Start / Stop / Goto / Pause / Load / Reset / Devamp all just need
// the right subclass constructed here.
void MainWindow::insertMemoCue()  { insertCueOfType(std::make_unique<cues::MemoCue>(),       tr("Memo")); }
void MainWindow::insertOscCue()   { insertCueOfType(std::make_unique<osc::OscCue>(),         tr("OSC")); }
void MainWindow::insertAudioCue() { insertCueOfType(std::make_unique<audio::AudioCue>(),     tr("Audio")); }
void MainWindow::insertFadeCue()  { insertCueOfType(std::make_unique<cues::FadeCue>(),       tr("Fade")); }
void MainWindow::insertLightCue() { insertCueOfType(std::make_unique<lighting::LightCue>(),  tr("Light")); }
void MainWindow::insertLightFadeCue() { insertCueOfType(std::make_unique<lighting::LightFadeCue>(), tr("Light Fade")); }
void MainWindow::insertVideoCue() { insertCueOfType(std::make_unique<video::VideoCue>(),     tr("Video")); }
void MainWindow::insertImageCue() { insertCueOfType(std::make_unique<video::ImageCue>(),     tr("Image")); }
void MainWindow::insertWaitCue()  { insertCueOfType(std::make_unique<cues::WaitCue>(),       tr("Wait")); }
void MainWindow::insertStartCue() { insertCueOfType(std::make_unique<cues::StartCue>(),      tr("Start")); }
void MainWindow::insertStopCue()  { insertCueOfType(std::make_unique<cues::StopCue>(),       tr("Stop")); }
void MainWindow::insertGotoCue()  { insertCueOfType(std::make_unique<cues::GotoCue>(),       tr("Goto")); }
void MainWindow::insertPauseCue() { insertCueOfType(std::make_unique<cues::PauseCue>(),      tr("Pause")); }
void MainWindow::insertLoadCue()  { insertCueOfType(std::make_unique<cues::LoadCue>(),       tr("Load")); }
void MainWindow::insertResetCue() { insertCueOfType(std::make_unique<cues::ResetCue>(),      tr("Reset")); }
void MainWindow::insertDevampCue(){ insertCueOfType(std::make_unique<cues::DevampCue>(),     tr("Devamp")); }
void MainWindow::insertGroupCue() { insertCueOfType(std::make_unique<cues::GroupCue>(),      tr("Group")); }
void MainWindow::insertMidiCue()  { insertCueOfType(std::make_unique<midi::MidiCue>(),       tr("MIDI")); }
void MainWindow::insertMscCue()   { insertCueOfType(std::make_unique<midi::MscCue>(),        tr("MSC")); }

void MainWindow::insertTextCue()
{
    // Text cue gets a default body string in addition to the name.
    auto cue = std::make_unique<video::TextCue>();
    cue->setField(QStringLiteral("text"), tr("Title"));
    insertCueOfType(std::move(cue), tr("Text"));
}

void MainWindow::requestLocalGo()
{
    if (!ui::SafeKey::instance()->allows(ui::SafeKey::Action::Go)) {
        statusBar()->showMessage(ui::SafeKey::instance()->blockedMessage(ui::SafeKey::Action::Go), 3000);
        return;
    }
    onGoRequested();
}

void MainWindow::requestAdvance()
{
    // Advance moves the music on, like GO: the safe key covers it too.
    if (!ui::SafeKey::instance()->allows(ui::SafeKey::Action::Go)) {
        statusBar()->showMessage(ui::SafeKey::instance()->blockedMessage(ui::SafeKey::Action::Go), 3000);
        return;
    }
    if (m_goEngine) m_goEngine->advance();
    updateAdvance();
}

void MainWindow::updateAdvance()
{
    if (!m_goEngine || !m_transport) return;
    const auto events = m_goEngine->playingEvents();
    const GoEngine::PlayingEvent *next = nullptr;
    for (const auto &e : events)
        if (e.advanceable()) { next = &e; break; }
    const auto *shown = next ? next : (events.empty() ? nullptr : &events.front());
    QString text, tip;
    if (shown) {
        using PS = audio::ActiveVoice::PlayState;
        const auto &e = *shown;
        switch (e.state) {
        case PS::Holding:   text = tr("Hold"); break;
        case PS::Vamping:   text = tr("Vamp · pass %1").arg(e.pass + 1); break;
        case PS::Leaving:   text = tr("Leaving…"); break;
        case PS::Repeating: text = tr("Repeat %1/%2").arg(e.pass + 1).arg(e.event.count); break;
        case PS::InSkip:    text = tr("Skip"); break;
        case PS::Normal:    text = tr("%1 in %2").arg(e.event.kindName(), ui::showClockText(e.inSeconds)); break;
        }
        const QString who = e.cue ? (e.cue->name().isEmpty() ? e.cue->typeName() : e.cue->name()) : QString();
        tip = QStringLiteral("%1: %2").arg(who, e.describe());
        const auto keys = m_actAdvance ? m_actAdvance->shortcut().toString(QKeySequence::NativeText) : QString();
        if (next && !keys.isEmpty()) tip += QStringLiteral(" (%1)").arg(keys);
    }
    m_transport->setAdvanceState(shown != nullptr, next != nullptr, text, tip);
    if (m_actAdvance) m_actAdvance->setEnabled(next != nullptr);
}

void MainWindow::deleteSelectedCue()
{
    if (!ui::SafeKey::instance()->allows(ui::SafeKey::Action::Delete)) {
        statusBar()->showMessage(ui::SafeKey::instance()->blockedMessage(ui::SafeKey::Action::Delete), 3000);
        return;
    }
    auto *list = m_workspace->activeCueList();
    if (!list) return;

    // Collect every selected row (the view is in ExtendedSelection mode).
    // Falls back to the current row if nothing is explicitly selected so
    // single-row Delete keeps working.
    QSet<int> rowSet;
    if (auto *sel = m_cueListView->selectionModel()) {
        for (const auto &idx : sel->selectedRows()) {
            if (idx.isValid()) rowSet.insert(idx.row());
        }
    }
    if (rowSet.isEmpty()) {
        const auto idx = m_cueListView->currentIndex();
        if (!idx.isValid()) return;
        rowSet.insert(idx.row());
    }

    // Sort descending so each removal doesn't shift the rows still to come.
    QList<int> rows(rowSet.begin(), rowSet.end());
    std::sort(rows.begin(), rows.end(), std::greater<int>());

    // Optional confirmation — opt-out via Preferences → General. Only
    // prompt when actually deleting more than one cue OR when the user
    // hasn't disabled the prompt; single-cue Delete with the prompt
    // off is one tap, undo-able, no friction needed.
    {
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        const bool confirm = s.value(QStringLiteral("general/confirmDelete"),
                                     true).toBool();
        if (confirm) {
            const QString msg = rows.size() == 1
                ? tr("Delete this cue?")
                : tr("Delete %1 cues?").arg(rows.size());
            const auto ans = QMessageBox::question(this, tr("Delete cue"),
                msg + QStringLiteral("\n\n") + tr("This is undoable."),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
            if (ans != QMessageBox::Yes) return;
        }
    }

    auto *stack = m_workspace->undoStack();
    if (rows.size() > 1) {
        stack->beginMacro(tr("Delete %1 Cues").arg(rows.size()));
        for (int row : rows) stack->push(new core::RemoveCueCommand(list, row));
        stack->endMacro();
        statusBar()->showMessage(tr("Deleted %1 cues").arg(rows.size()), 2500);
    } else {
        stack->push(new core::RemoveCueCommand(list, rows.first()));
    }
}

void MainWindow::toggleArmSelectedCue()
{
    auto *list = m_workspace->activeCueList();
    if (!list) return;

    // Collect selected rows, falling back to the current row so the
    // hotkey works on a single highlighted cue with nothing multi-selected.
    QList<int> rows;
    if (auto *sel = m_cueListView->selectionModel()) {
        for (const auto &idx : sel->selectedRows())
            if (idx.isValid()) rows << idx.row();
    }
    if (rows.isEmpty()) {
        const auto idx = m_cueListView->currentIndex();
        if (!idx.isValid()) return;
        rows << idx.row();
    }

    // Flip the whole selection to one uniform state, derived from the first
    // cue (arm-all if it's disarmed, else disarm-all), so a mixed selection
    // resolves predictably. The batch is a single undoable macro.
    auto *first = list->cueAt(rows.first());
    if (!first) return;
    const bool newArmed = !first->isArmed();

    auto *stack = m_workspace->undoStack();
    stack->beginMacro(newArmed ? tr("Arm cues") : tr("Disarm cues"));
    int changed = 0;
    for (int row : rows) {
        auto *c = list->cueAt(row);
        if (!c || c->isArmed() == newArmed) continue;
        stack->push(new core::EditCueFieldCommand(
            c, QStringLiteral("armed"),
            QVariant::fromValue(c->isArmed()),
            QVariant::fromValue(newArmed)));
        ++changed;
    }
    stack->endMacro();

    statusBar()->showMessage(
        newArmed ? tr("Armed %1 cue(s)").arg(changed)
                 : tr("Disarmed %1 cue(s)").arg(changed), 2500);
}

void MainWindow::renumberSelection()
{
    auto *list = m_workspace ? m_workspace->activeCueList() : nullptr;
    if (!list) return;

    // Collect selected rows in ascending order so renumbering walks
    // top-to-bottom matching the operator's mental model.
    QList<int> rows;
    if (auto *sel = m_cueListView->selectionModel()) {
        for (const auto &idx : sel->selectedRows()) {
            if (idx.isValid()) rows.append(idx.row());
        }
    }
    if (rows.isEmpty()) {
        const auto idx = m_cueListView->currentIndex();
        if (idx.isValid()) rows.append(idx.row());
    }
    if (rows.isEmpty()) {
        QMessageBox::information(this, tr("Renumber selection"),
            tr("Select one or more cues in the list first."));
        return;
    }
    std::sort(rows.begin(), rows.end());

    // Prompt for start + step. Default start = first selected cue's
    // current number, default step = the configured cue-numbering
    // step from Preferences → General (which defaults to 1.0).
    auto *firstCue = list->cueAt(rows.first());
    if (!firstCue) return;

    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    const double defaultStep = s.value(
        QStringLiteral("general/cueNumberStep"), 1.0).toDouble();

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Renumber %1 cue(s)").arg(rows.size()));
    auto *form = new QFormLayout(&dlg);

    auto *startSpin = new QDoubleSpinBox(&dlg);
    startSpin->setRange(0.0, 99999.0);
    startSpin->setDecimals(2);
    startSpin->setValue(firstCue->number());
    form->addRow(tr("Start at"), startSpin);

    auto *stepSpin = new QDoubleSpinBox(&dlg);
    stepSpin->setRange(0.01, 1000.0);
    stepSpin->setDecimals(2);
    stepSpin->setValue(defaultStep);
    form->addRow(tr("Step"), stepSpin);

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                    &dlg);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(bb);
    if (dlg.exec() != QDialog::Accepted) return;

    const double start = startSpin->value();
    const double step  = stepSpin->value();

    // Single undo macro so one Ctrl-Z reverts the whole renumber.
    auto *stack = m_workspace->undoStack();
    stack->beginMacro(tr("Renumber %1 cues").arg(rows.size()));
    double n = start;
    for (int row : rows) {
        if (auto *c = list->cueAt(row)) {
            stack->push(new core::EditCueFieldCommand(c,
                QStringLiteral("number"),
                QVariant(c->number()),
                QVariant(n)));
            n += step;
        }
    }
    stack->endMacro();
    statusBar()->showMessage(tr("Renumbered %1 cues from %2 step %3")
        .arg(rows.size()).arg(start, 0, 'f', 2).arg(step, 0, 'f', 2), 3000);
}

// ---------- Auto-save journal -------------------------------------------
//
// Strategy: every undo-stack change schedules a debounced write (1.5 s).
// The journal is a full ShowFile snapshot in
//   <AppDataLocation>/journals/<sessionId>.journal
// On clean save, close, or load, we delete the journal. On startup we
// scan that folder; any leftover journal means the previous session
// died unexpectedly, and we offer to recover.
//
// Each instance holds "<journal>.lock" while its journal exists, so a
// second quewi running alongside never offers (or deletes) a journal
// that's still live — only ones whose owner has died.

void MainWindow::scheduleJournal()
{
    if (!m_journalTimer) {
        m_journalTimer = new QTimer(this);
        m_journalTimer->setSingleShot(true);
        m_journalTimer->setInterval(1500);
        connect(m_journalTimer, &QTimer::timeout, this, &MainWindow::writeJournal);
    }
    if (m_journalPath.isEmpty()) {
        const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                            + QStringLiteral("/journals");
        QDir().mkpath(dir);
        m_journalPath = dir + QStringLiteral("/")
                      + QUuid::createUuid().toString(QUuid::WithoutBraces)
                      + QStringLiteral(".journal");
        // Lock before the first write, so the journal is never on disk
        // unowned. (A fresh UUID can't be held by anyone else.)
        m_journalLock = show::lockJournal(m_journalPath);
    }
    m_journalTimer->start();
}

void MainWindow::writeJournal()
{
    if (!m_workspace || m_journalPath.isEmpty()) return;
    // Nothing unsaved → nothing to recover. (Loading a show fires change
    // signals before it's marked clean; don't journal a pristine show.)
    if (!m_workspace->isDirty()) return;
    show::ShowFile::save(m_journalPath, *m_workspace);
}

void MainWindow::clearJournal()
{
    if (m_journalTimer) m_journalTimer->stop();
    if (!m_journalPath.isEmpty()) {
        QFile::remove(m_journalPath);
        m_journalPath.clear();
    }
    // After the journal is gone — releasing deletes the lock file.
    m_journalLock.reset();
}

bool MainWindow::recoverFromJournalIfPresent()
{
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                        + QStringLiteral("/journals");
    // Only journals whose owner is gone, newest first, each now locked by us.
    // A journal another running quewi is writing isn't in this list, so it's
    // neither offered nor deleted below.
    auto orphans = show::claimOrphanedJournals(dir);
    if (orphans.empty()) return false;

    const auto answer = QMessageBox::question(this,
        tr("Recover unsaved work?"),
        tr("quewi found %1 unsaved show%2 from a previous session. Recover the most "
           "recent? You can save it under a new name once it's open.")
            .arg(orphans.size()).arg(orphans.size() == 1 ? QString() : QStringLiteral("s")),
        QMessageBox::Yes | QMessageBox::No);

    bool recovered = false;
    if (answer == QMessageBox::Yes) {
        const QString journal = orphans.front().path;
        if (loadShowFromPath(journal)) {
            recovered = true;
            m_currentPath.clear(); // force Save As; this isn't a real .quewi yet
            // The load put the journal's path in Open Recent — it isn't a show.
            forgetRecentFile(journal);
            // It IS unsaved work. The loader marks every show clean, so a
            // recovered show used to close without a save prompt — and the
            // journal was already deleted, so the work was gone for good.
            m_workspace->markModified();
            // Keep journaling into the same file until it's properly saved,
            // so a second crash before then still has it — and keep its lock.
            m_journalPath = journal;
            m_journalLock = std::move(orphans.front().lock);
            orphans.erase(orphans.begin());
            writeJournal();
            updateTitle();
            statusBar()->showMessage(tr("Recovered from journal — save it to keep it"), 6000);
        }
    }

    // Clean the other leftover journals so we don't ask again. (Declined →
    // they're fine losing it.) Each lock is released after its journal is
    // removed, taking the lock file with it.
    for (auto &o : orphans) {
        QFile::remove(o.path);
        o.lock.reset();
    }
    return recovered;
}

void MainWindow::forgetRecentFile(const QString &path)
{
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    auto list = s.value(QStringLiteral("ui/recentFiles")).toStringList();
    list.removeAll(QFileInfo(path).absoluteFilePath());
    s.setValue(QStringLiteral("ui/recentFiles"), list);
    rebuildRecentMenu();
}

void MainWindow::showPreflight()
{
    ui::PreflightDialog dlg(m_workspace.get(), this);
    dlg.exec();
}

// The show came from another computer (or the tracks moved): point every
// cue whose file isn't there at the same-named file in a folder you pick.
void MainWindow::relinkMedia()
{
    if (!m_workspace) return;
    const auto missing = core::missingMedia(m_workspace.get());
    if (missing.count == 0) {
        QMessageBox::information(this, tr("Relink missing files"),
            tr("Every cue's file is where the show says it is. Nothing to relink."));
        return;
    }
    const QString start = m_currentPath.isEmpty() ? QString() : QFileInfo(m_currentPath).absolutePath();
    const QString folder = QFileDialog::getExistingDirectory(this,
        tr("%n file(s) can't be found. Choose the folder they're in on this computer", nullptr,
           int(missing.paths.size())), start);
    if (folder.isEmpty()) return;
    const auto r = core::relinkMissingMedia(m_workspace.get(), folder);
    prewarmAudioCues();   // decode what was found, so the next GO plays
    QString text = r.stillMissing.isEmpty()
        ? tr("Found all of them: %n cue(s) relinked.", nullptr, r.relinked)
        : tr("%1 cue(s) relinked. %n file(s) weren't in that folder — run this again and pick "
             "the folder they're in.", nullptr, int(r.stillMissing.size())).arg(r.relinked);
    QMessageBox box(QMessageBox::Information, tr("Relink missing files"), text, QMessageBox::Ok, this);
    QString detail;
    if (!r.stillMissing.isEmpty())
        detail += tr("Still missing:") + QLatin1Char('\n') + r.stillMissing.join(QLatin1Char('\n'));
    if (!r.ambiguous.isEmpty()) {
        if (!detail.isEmpty()) detail += QStringLiteral("\n\n");
        detail += tr("Found more than once in that folder (the closest match was used):")
                + QLatin1Char('\n') + r.ambiguous.join(QLatin1Char('\n'));
    }
    if (!detail.isEmpty()) box.setDetailedText(detail);
    if (r.relinked > 0) box.setInformativeText(tr("Edit → Undo puts the old locations back. Save the show to keep the new ones."));
    box.exec();
}

void MainWindow::showCommandPalette()
{
    showCommandMenu(false);
}

void MainWindow::showCommandMenu(bool keys, const QString &typed)
{
    // Everything the menu can reach, as values and callbacks. Transport
    // (GO / Panic / Pause / Fade All) is deliberately not here: those
    // aren't menu-bar actions, and the menu has no other way to fire a cue.
    ui::CommandContext ctx;
    ctx.menuBar = menuBar();
    ctx.showMode = m_showMode;

    if (auto *list = m_model ? m_model->cueList() : nullptr) {
        for (int row = 0; row < list->cueCount(); ++row) {
            auto *c = list->cueAt(row);
            if (!c) continue;
            ui::CommandContext::CueEntry e;
            e.id = c->id();
            e.number = c->number();
            e.name = c->name();
            e.type = c->typeName();
            e.hasEditor = c->typeKey() == QLatin1String("audio") || c->typeKey() == QLatin1String("video");
            ctx.cues.append(e);
        }
    }
    auto cueById = [this](const QUuid &id) -> std::pair<cues::Cue *, int> {
        auto *list = m_model ? m_model->cueList() : nullptr;
        if (!list) return {nullptr, -1};
        for (int row = 0; row < list->cueCount(); ++row)
            if (auto *c = list->cueAt(row); c && c->id() == id) return {c, row};
        return {nullptr, -1};
    };
    ctx.standByCue = [this, cueById](const QUuid &id) {
        const auto [c, row] = cueById(id);
        if (c && m_cueListView) m_cueListView->setCurrentIndex(m_model->index(row, 0));
    };
    ctx.editCue = [this, cueById](const QUuid &id) {
        if (auto *c = cueById(id).first) openEditorFor(c);
    };

    if (m_workspace) {
        const bool normalPage = !m_centerStack || m_centerStack->currentIndex() == 0;
        for (const auto &l : m_workspace->cueLists()) {
            ui::CommandContext::ListEntry e;
            e.id = l->id();
            e.name = l->name();
            e.kind = l->kind() == core::CueList::Kind::Soundboard ? QStringLiteral("soundboard")
                   : l->kind() == core::CueList::Kind::Mix        ? QStringLiteral("mix")
                                                                   : QStringLiteral("cue list");
            e.current = normalPage && l->kind() == core::CueList::Kind::Normal
                     && m_model && l.get() == m_model->cueList();
            ctx.lists.append(e);
        }
    }
    ctx.switchList = [this](const QUuid &id) {
        if (!m_workspace) return;
        for (const auto &l : m_workspace->cueLists())
            if (l->id() == id) { selectListTab(l.get()); return; }
    };

    {
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        for (const auto &p : s.value(QStringLiteral("ui/recentFiles")).toStringList())
            if (QFileInfo::exists(p) && p != m_currentPath) ctx.recentShows << p;
    }
    ctx.openRecent = [this](const QString &p) { openRecent(p); };
    ctx.preferencePages = ui::commandMenuPreferencePages();
    ctx.openPreferences = [this](const QString &page) { showPreferencesPage(page); };

    ui::CommandMenu menu(ctx, this);
    if (keys) {
        // A pinned chord runs without opening anything; otherwise the typed
        // letter drills into the key menu.
        if (!(!typed.isEmpty() && menu.runChord(typed.at(0)))) {
            menu.openKeys(typed);
            if (!menu.hasPending()) menu.exec();
        }
    } else {
        menu.openSearch();
        menu.exec();
    }
    if (auto fn = menu.takePending()) fn();
}

void MainWindow::showShortcutsDialog()
{
    ui::ShortcutsDialog dlg(m_shortcuts, this);
    dlg.exec();
}

void MainWindow::showAbout()
{
    ui::AboutDialog dlg(this);
    dlg.exec();
}

void MainWindow::showNotifications()
{
    ui::NotificationsDialog dlg(this);
    dlg.exec();
    m_unreadNotifs = 0;
    refreshNotifBadge();
}

QString MainWindow::mediaImportDir() const
{
    // Download into a 'media' folder next to the saved show so the
    // show stays self-contained and portable; fall back to a default
    // under the user's Music folder for an untitled show.
    if (!m_currentPath.isEmpty())
        return QFileInfo(m_currentPath).absolutePath() + QStringLiteral("/media");
    return QStandardPaths::writableLocation(QStandardPaths::MusicLocation)
         + QStringLiteral("/quewi-imports");
}

void MainWindow::openEditorFor(cues::Cue *cue)
{
    if (auto *vc = qobject_cast<video::VideoCue *>(cue)) openVideoEditor(vc);
    else openAudioEditor(cue);
}

ui::VideoEditorWindow *MainWindow::openVideoEditor(video::VideoCue *cue)
{
    if (!cue) return nullptr;
    if (auto existing = m_videoEditors.value(cue)) {
        existing->show();
        existing->raise();
        existing->activateWindow();
        return existing;
    }
    auto *editor = new ui::VideoEditorWindow(cue, m_workspace->undoStack(), this);
    m_videoEditors.insert(cue, editor);
    connect(editor, &QObject::destroyed, this, [this, cue] { m_videoEditors.remove(cue); });
    connect(editor, &ui::VideoEditorWindow::editSoundRequested,
            this, [this](audio::AudioCue *sound) { openAudioEditor(sound); });
    connect(editor, &ui::VideoEditorWindow::lightingRequested, this,
            [this](audio::AudioCue *sound) {
                if (auto *ae = openAudioEditor(sound)) ae->showLightingTab();
            });
    editor->show();
    return editor;
}

ui::AudioEditorWindow *MainWindow::openAudioEditor(cues::Cue *cue)
{
    auto *ac = qobject_cast<audio::AudioCue *>(cue);
    if (!ac) return nullptr;
    ac->prepare();
    auto *editor = new ui::AudioEditorWindow(ac, this);
    // A video's soundtrack belongs to its video cue: that's the cue its
    // triggers are "on" (fire-cue lookup, and it can't fire itself).
    cues::Cue *owner = qobject_cast<video::VideoCue *>(ac->parent());
    if (!owner) owner = ac;
    midi::MidiEngine *midi = m_midiEngine.get();
    editor->setTriggerSupport(m_workspace.get(), m_workspace->undoStack(),
        [midi] { return midi ? midi->outputPortNames() : QStringList(); });
    editor->setDeskFeedback(m_eosFeedback);      // "● Record from desk" (read-only)
    QPointer<cues::Cue> ownerPtr(owner);
    connect(editor, &ui::AudioEditorWindow::testTriggerRequested, this,
            [this, ownerPtr](const audio::TriggerAction &a) {
                if (m_goEngine) m_goEngine->sendTriggerAction(a, ownerPtr.data());
            });
    connect(editor, &ui::AudioEditorWindow::lightingDeskSettingsRequested, this,
            [this, editor] {
                if (ui::LightingDeskDialog::edit(editor))
                    editor->refreshLightingDesk();   // the desk changed
            });
    connect(m_goEngine.get(), &GoEngine::triggerFired, editor,
            [editor, ownerPtr](cues::Cue *firedOwner, const QUuid &id, const QString &, bool) {
                if (firedOwner && firedOwner == ownerPtr) editor->flashTrigger(id);
            });
    editor->show();
    return editor;
}

void MainWindow::showMediaImport()
{
    // One-time legal disclaimer before the importer is usable.
    if (!ui::MediaImportDialog::confirmDisclaimer(this)) return;

    ui::MediaImportDialog dlg(mediaImportDir(), this);
    if (dlg.exec() != QDialog::Accepted) return;
    const QString path = dlg.importedPath();
    if (path.isEmpty()) return;
    const QString base = QFileInfo(path).completeBaseName();

    // Turn the download into the matching cue type, dropped after the
    // current selection like any other New-cue action.
    if (dlg.importedIsAudio()) {
        auto cue = std::make_unique<audio::AudioCue>();
        cue->setField(QStringLiteral("filePath"), path);
        // The list takes ownership (insertCueOfType drops the cue only when
        // there's no active list, checked here first).
        auto *raw = cue.get();
        const bool inserted = m_workspace && m_workspace->activeCueList();
        insertCueOfType(std::move(cue), base);
        prewarmAudioCues();   // decode it so it's ready to fire
        if (inserted && dlg.openEditorAfter()) openAudioEditor(raw);
    } else {
        auto cue = std::make_unique<video::VideoCue>();
        cue->setField(QStringLiteral("filePath"), path);
        insertCueOfType(std::move(cue), base);
    }
    statusBar()->showMessage(tr("Imported %1").arg(QFileInfo(path).fileName()),
                             4000);
}

void MainWindow::refreshNotifBadge()
{
    if (!m_notifBadge) return;
    if (m_unreadNotifs <= 0) {
        m_notifBadge->setVisible(false);
        return;
    }
    m_notifBadge->setVisible(true);
    m_notifBadge->setText(tr("⚠ %1").arg(m_unreadNotifs));
}

// ── Recent files ───────────────────────────────────────────────────────
// MRU list is persisted in QSettings under ui/recentFiles. We cap it at
// 8 visible entries and prune missing files on every rebuild — operators
// tend to rename / move show files and stale entries are noise.
namespace { constexpr int kMaxRecentFiles = 8; }

void MainWindow::noteRecentFile(const QString &path)
{
    if (path.isEmpty()) return;
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    auto list = s.value(QStringLiteral("ui/recentFiles")).toStringList();
    const auto canonical = QFileInfo(path).absoluteFilePath();
    list.removeAll(canonical);
    list.prepend(canonical);
    while (list.size() > kMaxRecentFiles) list.removeLast();
    s.setValue(QStringLiteral("ui/recentFiles"), list);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu()
{
    if (!m_recentMenu) return;
    m_recentMenu->clear();
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    auto list = s.value(QStringLiteral("ui/recentFiles")).toStringList();

    // Drop entries whose files no longer exist so the menu stays honest.
    QStringList live;
    for (const auto &p : list)
        if (QFileInfo::exists(p)) live << p;
    if (live != list) s.setValue(QStringLiteral("ui/recentFiles"), live);

    if (live.isEmpty()) {
        auto *empty = m_recentMenu->addAction(tr("(none)"));
        empty->setEnabled(false);
        return;
    }
    for (const auto &p : live) {
        const auto label = QFileInfo(p).fileName();
        auto *act = m_recentMenu->addAction(label);
        act->setToolTip(p);
        connect(act, &QAction::triggered, this, [this, p]{ openRecent(p); });
    }
    m_recentMenu->addSeparator();
    auto *clear = m_recentMenu->addAction(tr("Clear list"));
    connect(clear, &QAction::triggered, this, [this]{
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        s.remove(QStringLiteral("ui/recentFiles"));
        rebuildRecentMenu();
    });
}

void MainWindow::openRecent(const QString &path)
{
    if (collabGuestRefusesSwap()) return;
    if (!maybeSaveChanges()) return;
    if (!QFileInfo::exists(path)) {
        statusBar()->showMessage(tr("File no longer exists: %1").arg(path), 4000);
        rebuildRecentMenu();
        return;
    }
    loadShowFromPath(path);
}

void MainWindow::toggleShowMode()
{
    const bool wantOn = m_actShowMode ? m_actShowMode->isChecked() : !m_showMode;

    // Password gate. The operator sets an unlock PIN in
    // Preferences → Show Mode (stored plaintext at "showmode/pin" —
    // this is a fat-finger guard against accidental edits mid-show,
    // not a security boundary, so plaintext in per-user QSettings is
    // fine). A legacy SHA-256 hash at "showMode/passwordHash" set by
    // older builds' inline prompt is still honoured for verification
    // so nobody's existing lock breaks on upgrade.
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    const QString  storedPin  =
        s.value(QStringLiteral("showmode/pin")).toString();
    const QByteArray legacyHash =
        s.value(QStringLiteral("showMode/passwordHash")).toByteArray();
    const bool hasLock = !storedPin.isEmpty() || !legacyHash.isEmpty();

    auto pinMatches = [&](const QString &entered) -> bool {
        if (!storedPin.isEmpty()) return entered == storedPin;
        const QByteArray h = QCryptographicHash::hash(
            entered.toUtf8(), QCryptographicHash::Sha256).toHex();
        return h == legacyHash;
    };

    if (wantOn && !m_showMode) {
        // Entering: if no lock configured, point the operator at the
        // Preferences page rather than running a second, divergent
        // password-set flow (the old inline prompt wrote a different
        // settings key, so a PIN set here never matched the one set
        // in Preferences — that bug is why this is now a one-way nudge).
        if (!hasLock) {
            statusBar()->showMessage(
                tr("Show Mode on. Set an unlock PIN in "
                   "Preferences → Show Mode to require confirmation on exit."),
                5000);
        }
        m_showMode = true;
    } else if (!wantOn && m_showMode) {
        // Exiting: require the PIN if one is set.
        if (hasLock) {
            bool ok = false;
            const auto entered = QInputDialog::getText(this, tr("Exit Show Mode"),
                tr("Enter Show Mode PIN:"),
                QLineEdit::Password, QString(), &ok);
            if (!ok) {
                if (m_actShowMode) m_actShowMode->setChecked(true);   // revert
                return;
            }
            if (!pinMatches(entered)) {
                QMessageBox::warning(this, tr("Show Mode"),
                    tr("Incorrect PIN. Show Mode stays locked."));
                if (m_actShowMode) m_actShowMode->setChecked(true);   // revert
                return;
            }
        }
        m_showMode = false;
    } else {
        m_showMode = wantOn;
    }
    applyShowMode();
}

void MainWindow::applyShowMode()
{
    // Disable everything destructive while in Show Mode. The transport
    // bar (GO / Pause / Fade All / Panic) and the cue list selection
    // remain live so the operator can still drive the show.
    // A guest whose host says read-only is locked the same way (but without
    // the rest of Show Mode: no stage-manager screen, menus stay theirs).
    const bool editLocked = m_showMode || m_collabReadOnly;
    const bool editable = !editLocked;
    if (m_inspector) m_inspector->setEnabled(editable);
    // A read-only guest can still move between lists to look.
    if (m_listTabs)  m_listTabs->setEnabled(!m_showMode);

    // Cue list itself stays selectable + GO-able but rejects edits.
    // The lock blocks drag-reorder, external file drops, cut/paste/
    // duplicate/delete shortcuts, and the right-click menu — all the
    // routes by which the operator could accidentally clobber the
    // show while pressing GO. See CueListView::setShowModeLocked.
    if (m_cueListView) m_cueListView->setShowModeLocked(editLocked);
    if (m_mixView)     m_mixView->setShowModeLocked(editLocked);
    if (m_matrixView)  m_matrixView->setLocked(editLocked);
    for (auto &v : m_detachedCueViews) if (v) v->setShowModeLocked(editLocked);

    // Disable the File, Edit, Cue and List menus — AND every action inside
    // them. Disabling only the menu headers left each inner action's shortcut
    // live (Qt matches it through the menubar and never checks the header),
    // and the command palette ran them too: Delete, Ctrl+Z, the new-cue keys,
    // even Ctrl+W (close show → stops everything) all worked mid-show.
    std::function<void(QMenu *, QList<QAction *> &)> collect =
        [&collect](QMenu *menu, QList<QAction *> &out) {
            for (QAction *a : menu->actions()) {
                if (a->menu()) collect(a->menu(), out);
                else if (!a->isSeparator()) out.append(a);
            }
        };
    QList<QAction *> headers, inner;
    for (QAction *act : menuBar()->actions()) {
        const auto t = act->text().remove(QChar('&'));
        if (t == tr("Edit") || t == tr("Cue") || t == tr("List") || t == tr("File")) {
            headers.append(act);
            if (act->menu()) collect(act->menu(), inner);
        }
    }
    for (QAction *h : headers) h->setEnabled(editable);
    if (editLocked) {
        if (m_showModeLocked.isEmpty()) {
            for (QAction *a : inner) {
                if (a == m_actShowMode || a == m_actGo || a == m_actPanic) continue;
                // A read-only guest can still leave and save a copy.
                if (!m_showMode && (a == m_actLeave || a->text().contains(tr("Save &As"))))
                    continue;
                m_showModeLocked.append({QPointer<QAction>(a), a->isEnabled()});
                a->setEnabled(false);
            }
        }
    } else {
        for (const auto &[a, wasEnabled] : m_showModeLocked)
            if (a) a->setEnabled(wasEnabled);
        m_showModeLocked.clear();
        // Undo/Redo follow the stack, not the snapshot taken at lock time.
        if (m_workspace) {
            if (m_actUndo) m_actUndo->setEnabled(m_workspace->undoStack()->canUndo());
            if (m_actRedo) m_actRedo->setEnabled(m_workspace->undoStack()->canRedo());
        }
    }
    if (m_actShowMode) m_actShowMode->setEnabled(true); // always allow toggle

    // The stage-manager screen (Preferences → Show Mode can keep the old
    // locked cue list instead). It takes the whole window: the docks step
    // aside and come back on the way out.
    QSettings viewSettings(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    const bool smView = m_showMode
        && viewSettings.value(QStringLiteral("showmode/stageManagerView"), true).toBool();
    if (m_modeStack) m_modeStack->setCurrentIndex(smView ? 1 : 0);
    if (smView) {
        if (m_showModeHiddenDocks.isEmpty())
            for (auto *dock : {m_inspectorDock, m_lightingDock})
                if (dock && dock->isVisible()) {
                    m_showModeHiddenDocks.append(dock);
                    dock->hide();
                }
    } else {
        for (const auto &dock : m_showModeHiddenDocks) if (dock) dock->show();
        m_showModeHiddenDocks.clear();
    }
    if (m_showModeView) {
        m_showModeView->setPauseAllowed(viewSettings.value(QStringLiteral("showmode/allowPause"),
                                                           true).toBool());
    }
    if (m_showModeStrip) m_showModeStrip->setVisible(m_showMode && !smView);
    // Window-level drag-drop also dies in Show Mode — otherwise the
    // operator could drop a file anywhere on the window outside the
    // cue list and bypass the lock. setAcceptDrops false makes Qt
    // skip our dragEnter/drop overrides entirely.
    setAcceptDrops(!m_showMode);

    // Honour the Preferences → Show Mode toggles (previously written
    // but never read). "Hide the menu bar" gives the operator a
    // cleaner, harder-to-fat-finger surface during a run.
    QSettings smSettings(QStringLiteral("ServeGaming"),
                         QStringLiteral("quewi"));
    const bool hideMenu = smSettings
        .value(QStringLiteral("showmode/hideMenuBar"), false).toBool();
    menuBar()->setVisible(!(m_showMode && hideMenu));

    // "Allowed during Show Mode: Pause / resume" — when off, the
    // Pause action is disabled during a run so the operator can't
    // accidentally freeze a cue. GO and Panic are always live (hard
    // rule, see the Preferences hint).
    const bool allowPause = smSettings
        .value(QStringLiteral("showmode/allowPause"), true).toBool();
    if (m_actPause) m_actPause->setEnabled(!m_showMode || allowPause);
    if (m_actFadePause) m_actFadePause->setEnabled(!m_showMode || allowPause);
    if (m_actFadeInResume) m_actFadeInResume->setEnabled(!m_showMode || allowPause);

    updateTitle();
    statusBar()->showMessage(m_showMode ? tr("SHOW MODE — editing locked")
                                         : tr("Edit mode"), 2500);
}

void MainWindow::rebuildListTabs()
{
    if (!m_listTabs) return;
    QSignalBlocker blocker(m_listTabs);
    while (m_listTabs->count() > 0) m_listTabs->removeTab(0);
    if (!m_workspace) return;
    int currentIdx = 0;
    int idx = 0;
    for (const auto &list : m_workspace->cueLists()) {
        QString label = list->name();
        if (list->kind() == core::CueList::Kind::Soundboard)
            label = QStringLiteral("♪ %1").arg(label);
        else if (list->kind() == core::CueList::Kind::Mix)
            label = QStringLiteral("▤ %1").arg(label);
        else if (list->kind() == core::CueList::Kind::Matrix)
            label = QStringLiteral("▦ %1").arg(label);
        m_listTabs->addTab(label);
        m_listTabs->setTabData(idx, QVariant::fromValue(list->id()));
        if (list.get() == m_workspace->activeCueList()) currentIdx = idx;
        ++idx;
    }
    if (m_listTabs->count() > 0) m_listTabs->setCurrentIndex(currentIdx);

    // If the soundboard page is the one actually showing, keep its tab
    // highlighted (selecting a soundboard tab doesn't change activeCueList,
    // so the loop above would otherwise snap the highlight onto the set-list
    // tab while the center area still shows the board). Under the signal
    // blocker, so this only fixes the highlight — the visible page is intact.
    const auto pageKind = (m_centerStack && m_cartView && m_centerStack->currentWidget() == m_cartView)
                        ? core::CueList::Kind::Soundboard
                        : (m_centerStack && m_mixView && m_centerStack->currentWidget() == m_mixView)
                        ? core::CueList::Kind::Mix
                        : matrixShowing()
                        ? core::CueList::Kind::Matrix
                        : core::CueList::Kind::Normal;
    if (pageKind != core::CueList::Kind::Normal) {
        for (int i = 0; i < m_listTabs->count(); ++i) {
            const auto id = m_listTabs->tabData(i).toUuid();
            for (const auto &list : m_workspace->cueLists())
                if (list->id() == id && list->kind() == pageKind
                    && (pageKind != core::CueList::Kind::Matrix || list.get() == m_matrixView->cueList())) {
                    m_listTabs->setCurrentIndex(i);
                    break;
                }
        }
    }
    rebuildListGoButtons();
}

void MainWindow::onTabSelected(int index)
{
    if (!m_workspace || index < 0) return;
    // Remember where the list we're leaving was standing before the model
    // moves to another list.
    noteVisibleStandby();
    const auto id = m_listTabs->tabData(index).toUuid();
    for (const auto &list : m_workspace->cueLists()) {
        if (list->id() != id) continue;
        if (list->kind() == core::CueList::Kind::Soundboard) {
            // Show the board but DON'T change the active cue list or model —
            // the set list stays the GO context so opening the soundboard
            // never disturbs the running show.
            if (m_centerStack && m_cartView)
                m_centerStack->setCurrentWidget(m_cartView);
        } else if (list->kind() == core::CueList::Kind::Mix) {
            // Same rule as the soundboard: show the grid, leave the set list
            // as the GO context. A mix list has its own GO (see MixView).
            if (m_centerStack && m_mixView) {
                m_mixView->setCueList(list.get());
                m_centerStack->setCurrentWidget(m_mixView);
            }
        } else if (list->kind() == core::CueList::Kind::Matrix) {
            // The merged view of its source list: that list becomes the GO
            // context (so GO here is the same GO as on the source's tab) and
            // the matrix shows in place of the cue table.
            if (auto *src = ui::matrixSourceList(m_workspace.get(), list.get())) {
                if (m_model->cueList() != src) {
                    m_workspace->setActiveCueList(src);
                    m_model->setCueList(src);
                    restoreListStandby(src);
                    syncSelectionUi();
                }
            }
            if (m_centerStack && m_matrixView) {
                m_matrixView->setCueList(list.get());
                m_centerStack->setCurrentWidget(m_matrixView);
            }
        } else {
            if (m_centerStack) m_centerStack->setCurrentIndex(0);
            m_workspace->setActiveCueList(list.get());
            m_model->setCueList(list.get());
            restoreListStandby(list.get());
            // A model reset clears the current row WITHOUT a change signal,
            // so switching to an empty list left the Inspector editing a cue
            // from the previous list and NEXT showing a cue GO won't fire.
            syncSelectionUi();
        }
        return;
    }
}

void MainWindow::syncSelectionUi()
{
    if (m_inspector) m_inspector->setCue(m_cueListView ? m_cueListView->currentCue() : nullptr);
    onSelectionChanged();
}

void MainWindow::selectListTab(core::CueList *list)
{
    // Page, model and GO context move together: adding a list while the
    // soundboard or mix page was up used to make the new list the GO target
    // while the old page stayed on screen; removing the mix list left an
    // empty grid up with a set-list tab highlighted.
    if (!list || !m_listTabs) return;
    for (int i = 0; i < m_listTabs->count(); ++i) {
        if (m_listTabs->tabData(i).toUuid() != list->id()) continue;
        if (m_listTabs->currentIndex() != i) {
            QSignalBlocker block(m_listTabs);
            m_listTabs->setCurrentIndex(i);
        }
        onTabSelected(i);
        return;
    }
}

void MainWindow::closeDetachedWindows()
{
    // They show the OUTGOING show's lists; after New/Open they'd sit there
    // blank (or worse, editing freed data).
    for (auto &w : m_detachedWindows) if (w) w->close();
    m_detachedWindows.clear();
    m_detachedModels.clear();
    m_detachedCueViews.clear();
}

core::CueList *MainWindow::getOrCreateSoundboardList()
{
    if (!m_workspace) return nullptr;
    for (const auto &list : m_workspace->cueLists())
        if (list->kind() == core::CueList::Kind::Soundboard)
            return list.get();
    auto list = std::make_unique<core::CueList>(tr("Soundboard"));
    list->setKind(core::CueList::Kind::Soundboard);
    return m_workspace->addCueList(std::move(list));
}

void MainWindow::addMixListTab()
{
    if (!m_workspace) return;

    // Unlike the soundboard, a show may want more than one mix list (a revival
    // with two casts, say), so this doesn't get-or-create a singleton — but
    // jumping to the existing one is the overwhelmingly common case, so do
    // that rather than pile up empty lists on repeat presses.
    core::CueList *list = nullptr;
    for (const auto &l : m_workspace->cueLists())
        if (l->kind() == core::CueList::Kind::Mix) { list = l.get(); break; }

    if (!list) {
        auto created = std::make_unique<core::CueList>(tr("Mix"));
        created->setKind(core::CueList::Kind::Mix);
        list = m_workspace->addCueList(std::move(created));
    }
    if (!list) return;

    rebuildListTabs();
    for (int i = 0; i < m_listTabs->count(); ++i)
        if (m_listTabs->tabData(i).toUuid() == list->id()) {
            m_listTabs->setCurrentIndex(i);
            onTabSelected(i);   // force the page switch even if already current
            break;
        }
    statusBar()->showMessage(tr("Mix grid ready"), 2500);
}

void MainWindow::addSoundboardTab()
{
    if (!m_workspace) return;
    auto *sb = getOrCreateSoundboardList();
    if (!sb) return;
    rebuildListTabs();
    bool shown = false;
    for (int i = 0; i < m_listTabs->count(); ++i)
        if (m_listTabs->tabData(i).toUuid() == sb->id()) {
            m_listTabs->setCurrentIndex(i);
            // setCurrentIndex only emits currentChanged on an actual change;
            // force the page switch in case the soundboard tab was already
            // current (e.g. it already existed and was showing).
            onTabSelected(i);
            shown = true;
            break;
        }
    // Always give feedback — if a board already existed and was current,
    // nothing above changes visibly, which read as "the button did nothing".
    statusBar()->showMessage(shown ? tr("Soundboard ready")
                                   : tr("Couldn't open the soundboard"), 2500);
}

void MainWindow::detachCueListTab(int idx)
{
    if (!m_workspace || idx < 0) return;
    const auto id = m_listTabs->tabData(idx).toUuid();
    core::CueList *list = nullptr;
    for (const auto &cl : m_workspace->cueLists())
        if (cl->id() == id) { list = cl.get(); break; }
    if (!list) return;

    // Floating top-level window mirroring this list. It shares the CueList, so
    // edits in either window stay in sync. Useful on a second monitor.
    auto *win = new QMainWindow(this);
    m_detachedWindows.append(win);
    win->setAttribute(Qt::WA_DeleteOnClose);
    win->setWindowFlag(Qt::Window);
    win->setWindowTitle(tr("%1 — quewi").arg(list->name()));

    // Detach the view that matches the list's KIND. This used to build a
    // CueListView unconditionally, so detaching a soundboard or a mix list
    // handed you a cue table of something that isn't a cue table — the tab
    // showed a pad grid, the detached window showed rows.
    switch (list->kind()) {
    case core::CueList::Kind::Mix: {
        auto *view = new ui::MixView(win);
        view->setWorkspace(m_workspace.get());
        view->setCueList(list);
        // Drive the main window's console connection rather than opening a
        // second one (a second /xremote slot or DM7 session). Its fires go
        // through the main view, so links and the transport DCA GO see them.
        view->setPrimary(m_mixView);
        connect(view, &ui::MixView::statusMessage, this,
                [this](const QString &t) { statusBar()->showMessage(t, 6000); });
        win->setCentralWidget(view);
        win->resize(900, 640);   // the grid is wide: cues x DCAs
        break;
    }
    case core::CueList::Kind::Soundboard: {
        // The board is one-per-show and the main tab still shows it, so this
        // is a genuine second view of the same CartGrid — which is the point
        // on a second monitor.
        auto *view = new ui::CartView(win);
        // The main soundboard owns the app-wide / system-wide pad keys; this
        // second view must not claim them too (both would go ambiguous).
        view->setSecondary(true);
        view->setWorkspace(m_workspace.get());
        view->setGoEngine(m_goEngine.get());
        connect(view, &ui::CartView::fireRequested,
                this, &MainWindow::fireSoundboardCue);
        connect(view, &ui::CartView::stopAllRequested,
                this, &MainWindow::stopSoundboard);
        // The detached board used to ignore dropped files and "Open in audio
        // editor…" — only fire and stop were wired.
        connect(view, &ui::CartView::fileDropped,
                this, &MainWindow::onCartFileDropped);
        connect(view, &ui::CartView::importUrlRequested,
                this, &MainWindow::importToPad);
        connect(view, &ui::CartView::editCueRequested,
                this, &MainWindow::openAudioEditor);
        win->setCentralWidget(view);
        win->resize(720, 560);
        break;
    }
    case core::CueList::Kind::Matrix: {
        // A second view of the same merged list — the SM's other monitor.
        // It reads the same desk link; standby / edits go through the main one.
        auto *view = new ui::MatrixView(win);
        view->setWorkspace(m_workspace.get());
        view->setDesk(m_eosCueLists, m_eosFeedback);
        view->setLiveProvider([this] {
            ui::MatrixLive live;
            if (auto *c = m_cueListView ? m_cueListView->nextCue() : nullptr) live.standby = c->id();
            live.running = m_runningCueIds;
            return live;
        });
        view->setLocked(m_showMode);
        view->setCueList(list);
        connect(view, &ui::MatrixView::standbyRequested, m_matrixView, &ui::MatrixView::standbyRequested);
        wireMatrixView(view);
        win->setCentralWidget(view);
        win->resize(1000, 700);
        break;
    }
    case core::CueList::Kind::Normal: {
        auto *model = new core::CueListModel(win);
        model->setCueList(list);
        auto *view = new ui::CueListView(win);
        view->setWorkspace(m_workspace.get());
        view->setModel(model);
        view->setShowModeLocked(m_showMode);
        m_detachedCueViews.append(view);
        // This window used to be half-wired: Space did nothing, selecting a
        // cue didn't reach the Inspector, and dropped files were accepted then
        // thrown away.
        connect(view, &ui::CueListView::goRequested, this, [this, view, model] {
            auto *cue = view->nextCue();
            if (!cue || !m_goEngine || collabBlocksLocalFire()) return;
            m_goEngine->fire(cue);
            // Advance THIS window's playhead the same way the main list does.
            if (auto *target = m_goEngine->standbyAfter(cue)) {
                for (int r = 0; r < model->rowCount(); ++r)
                    if (model->cueAt(model->index(r, 0)) == target) {
                        view->setCurrentIndex(model->index(r, 0));
                        return;
                    }
            }
            view->setPlayheadPastEnd();
        });
        connect(view, &ui::CueListView::currentCueChanged,
                this, [this](cues::Cue *cue) { if (m_inspector) m_inspector->setCue(cue); });
        connect(view, &ui::CueListView::filesDropped, this,
                [this, list](const QList<QUrl> &urls, int row) {
                    insertCuesFromUrls(urls, row, list);
                });
        win->setCentralWidget(view);
        win->resize(540, 640);
        m_detachedModels.append(model);  // QPointer auto-nulls when the window closes
        break;
    }
    }

    win->show();
    win->raise();
    statusBar()->showMessage(tr("Detached \"%1\"").arg(list->name()), 2500);
}

void MainWindow::addCueListTab()
{
    if (!m_workspace) return;
    bool ok = false;
    const auto name = QInputDialog::getText(this, tr("New cue list"),
        tr("Name:"), QLineEdit::Normal,
        tr("List %1").arg(int(m_workspace->cueLists().size()) + 1), &ok);
    if (!ok || name.isEmpty()) return;
    auto list = std::make_unique<core::CueList>(name);
    auto *raw = m_workspace->addCueList(std::move(list));
    m_workspace->setActiveCueList(raw);
    rebuildListTabs();
    selectListTab(raw);
}

void MainWindow::renameCueListTab()
{
    if (!m_workspace || !m_workspace->activeCueList()) return;
    auto *list = m_workspace->activeCueList();
    bool ok = false;
    const auto name = QInputDialog::getText(this, tr("Rename cue list"),
        tr("Name:"), QLineEdit::Normal, list->name(), &ok);
    if (!ok || name.isEmpty()) return;
    m_workspace->undoStack()->push(new core::RenameCueListCommand(list, name));
    rebuildListTabs();
}

void MainWindow::removeCueListTab()
{
    // Menu-bar "Remove current" → delete whichever tab is showing.
    removeCueListAt(m_listTabs ? m_listTabs->currentIndex() : -1);
}

void MainWindow::removeCueListAt(int idx)
{
    if (!m_workspace || !m_listTabs || idx < 0 || idx >= m_listTabs->count())
        return;
    // Resolve the tab to its cue list by id (tab order ≠ workspace order once
    // lists have been drag-reordered, so index alone isn't enough).
    const auto id = m_listTabs->tabData(idx).toUuid();
    core::CueList *list = nullptr;
    for (const auto &cl : m_workspace->cueLists())
        if (cl->id() == id) { list = cl.get(); break; }
    if (!list) return;
    // Never remove the last NORMAL list — the soundboard isn't a valid
    // set-list home (its pad cues would surface in the cue table and GO).
    if (list->kind() == core::CueList::Kind::Normal) {
        int normals = 0;
        for (const auto &cl : m_workspace->cueLists())
            if (cl->kind() == core::CueList::Kind::Normal) ++normals;
        if (normals <= 1) {
            statusBar()->showMessage(tr("Can't remove the last cue list"), 2500);
            return;
        }
    }
    if (QMessageBox::question(this, tr("Remove cue list"),
            tr("Remove \"%1\" and all its cues?").arg(list->name()))
        != QMessageBox::Yes) return;
    m_workspace->takeCueList(list->id());
    // The destroyed list and its cues may still be referenced by raw Cue*/
    // CueList* pointers in commands sitting on the shared undo stack; a later
    // undo/redo would dereference freed memory. The removal isn't undoable, so
    // drop the history. (Mirrors AudioEditorModel's m_undoStack.clear().)
    if (auto *stack = m_workspace->undoStack()) stack->clear();
    auto *active = m_workspace->activeCueList();
    rebuildListTabs();
    if (active) selectListTab(active);
}

void MainWindow::onSelectionChanged()
{
    noteVisibleStandby();
    auto *cue = m_cueListView->nextCue();
    m_transport->setNextCue(cue);
    refreshListGoStates();
    noteCollabSelection();
}

void MainWindow::updateTitle()
{
    const QString displayName = m_currentPath.isEmpty()
        ? tr("Untitled")
        : QFileInfo(m_currentPath).completeBaseName();
    const QString fileName = m_currentPath.isEmpty()
        ? tr("Untitled")
        : QFileInfo(m_currentPath).fileName();
    QString dirty = m_workspace && m_workspace->isDirty() ? QStringLiteral("*") : QString();
    if (collabGuestJoined()) {
        // The host's show: its name, whose it is, and the host's own dirty flag.
        dirty = m_collabGuest->state().dirty ? QStringLiteral("*") : QString();
        setWindowTitle(tr("%1%2 (joined %3) — quewi v%4")
            .arg(m_workspace ? m_workspace->name() : QString(), dirty,
                 m_collabGuest->hostName(), QStringLiteral(QUEWI_VERSION)));
    } else {
        setWindowTitle(QStringLiteral("%1%2 — quewi v%3")
            .arg(fileName, dirty, QStringLiteral(QUEWI_VERSION)));
    }

    // Push the OSC remotes their copy of the title so they don't
    // have to poll /quewi/query/showName to keep their badges in
    // sync. Re-pushes on dirty-state toggle too — operators see the
    // asterisk in the GUI title bar, so remotes should see it
    // through the same signal. pushOscNotify no-ops when there
    // are no subscribers; no need to gate this call.
    pushOscNotify(QStringLiteral("/quewi/notify/showName/changed"),
        { osc::Argument::s(QStringLiteral("%1%2").arg(displayName, dirty)) });
}

void MainWindow::runInAppInstall(const QString &msiUrl)
{
    UpdateInstaller::logStep(QStringLiteral("runInAppInstall: entry url=%1").arg(msiUrl));
    auto *installer = new UpdateInstaller(this);
    auto *prog = new QProgressDialog(tr("Downloading update…"),
                                     tr("Cancel"), 0, 100, this);
    prog->setWindowTitle(tr("Installing update"));
    prog->setWindowModality(Qt::ApplicationModal);
    prog->setMinimumDuration(0);
    prog->setAutoClose(false);
    prog->setAutoReset(false);

    connect(installer, &UpdateInstaller::progress, prog,
        [prog](qint64 received, qint64 total) {
            if (total > 0) {
                prog->setMaximum(int(total / 1024));
                prog->setValue(int(received / 1024));
                prog->setLabelText(tr("Downloading update… %1 / %2 KB")
                    .arg(received / 1024).arg(total / 1024));
            } else {
                prog->setLabelText(tr("Downloading update… %1 KB")
                    .arg(received / 1024));
            }
        });
    // The path is taken BY VALUE. The signal passes a reference to the
    // installer's own m_localPath, and the installer is deleteLater()'d just
    // below — which Qt 6 carries out inside the confirm dialog's nested event
    // loop. Holding a reference, the path the user said Yes to was freed
    // memory: launchInstaller got garbage ("SFX.quewi C:\Users\...",
    // random bytes), crashed or reported "file does not exist", and quewi
    // just closed. (Also the old "corrupted-looking path" reports.)
    connect(installer, &UpdateInstaller::downloadFinished, this,
        [this, prog, installer](QString localPath) {
            UpdateInstaller::logStep(QStringLiteral(
                "runInAppInstall: downloadFinished, showing confirm dialog"));
            // Free the downloader only once this handler (and its dialogs)
            // is done — never from inside a nested dialog loop while it is
            // still mid-emit. Closing the progress dialog emits canceled(),
            // which would schedule that deletion early, so detach it first.
            const auto freeInstaller = qScopeGuard([installer] { installer->deleteLater(); });
            QObject::disconnect(prog, &QProgressDialog::canceled, installer, nullptr);
            prog->close();
            prog->deleteLater();
            const QString installPrompt =
#if defined(Q_OS_WIN)
                localPath.endsWith(QStringLiteral(".msi"), Qt::CaseInsensitive)
                ? tr("Download complete. quewi will close, install the update "
                     "(you'll see one Windows permission prompt and a short "
                     "progress bar), then reopen automatically. Continue?")
                : tr("Download complete. quewi will close, update itself, "
                     "and reopen automatically. Continue?");
#else
                tr("Download complete. quewi will close, install the update, "
                   "and reopen automatically. Continue?");
#endif
            QMessageBox confirm(this);
            confirm.setIcon(QMessageBox::Question);
            confirm.setWindowTitle(tr("Install update"));
            confirm.setText(installPrompt);
            confirm.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
            confirm.setDefaultButton(QMessageBox::Yes);
            QSettings updSettings(QStringLiteral("ServeGaming"),
                                  QStringLiteral("quewi"));
            auto *reopenCheck = new QCheckBox(
                tr("Reopen quewi when the update finishes"), &confirm);
            reopenCheck->setChecked(updSettings.value(
                QStringLiteral("update/reopenAfter"), true).toBool());
            confirm.setCheckBox(reopenCheck);
            const auto answer = confirm.exec();
            UpdateInstaller::logStep(QStringLiteral(
                "runInAppInstall: confirm answer=%1")
                .arg(answer == QMessageBox::Yes ? QStringLiteral("Yes")
                                                : QStringLiteral("No")));
            // Ask about unsaved work BEFORE launching: the installer waits
            // for quewi to exit, so a Cancel on a save prompt after launch
            // would leave it waiting with nothing to install over.
            if (answer == QMessageBox::Yes && !maybeSaveChanges()) {
                UpdateInstaller::logStep(QStringLiteral(
                    "runInAppInstall: save prompt cancelled, not installing"));
                return;
            }
            if (answer == QMessageBox::Yes) {
                const bool reopen = reopenCheck->isChecked();
                updSettings.setValue(QStringLiteral("update/reopenAfter"), reopen);
                const bool launched =
                    UpdateInstaller::launchInstaller(localPath, reopen);
                UpdateInstaller::logStep(QStringLiteral(
                    "runInAppInstall: launchInstaller returned %1")
                    .arg(launched ? QStringLiteral("true (quitting)")
                                  : QStringLiteral("false (showing fallback)")));
                if (launched) {
                    // The installer/helper waits for quewi to exit before it
                    // swaps files and relaunches — so we MUST exit now.
                    quitForUpdate();
                } else {
                    // Two recurring bug reports said this dialog showed
                    // a corrupted-looking path. Defensive rewrite:
                    //   1. Don't put the path in the dialog at all —
                    //      derive the folder fresh from QStandardPaths
                    //      so it's guaranteed-valid even if localPath
                    //      itself is somehow garbage.
                    //   2. Log the raw localPath bytes to a known file
                    //      so future reports include actual evidence
                    //      instead of relying on dialog screenshots.
                    //   3. Open folder uses the SAME guaranteed-valid
                    //      Downloads path, not localPath.
                    const QString downloadsDir =
                        QStandardPaths::writableLocation(
                            QStandardPaths::DownloadLocation);
                    const QString fileName =
                        QFileInfo(localPath).fileName();
                    const QString logDir =
                        QStandardPaths::writableLocation(
                            QStandardPaths::AppDataLocation);
                    QDir().mkpath(logDir);
                    const QString logPath =
                        logDir + QStringLiteral("/update-debug.log");
                    if (QFile log(logPath); log.open(QIODevice::Append
                                                    | QIODevice::Text)) {
                        QTextStream ts(&log);
                        ts << QDateTime::currentDateTime().toString(Qt::ISODate)
                           << " launch failed\n"
                           << "  localPath bytes: " << localPath << "\n"
                           << "  localPath utf8 hex: "
                           << localPath.toUtf8().toHex(' ') << "\n"
                           << "  downloadsDir: " << downloadsDir << "\n"
                           << "  fileName: " << fileName << "\n\n";
                    }
                    qWarning() << "UpdateInstaller: launch failed."
                               << "localPath=" << localPath
                               << "downloads=" << downloadsDir
                               << "fileName=" << fileName;

                    QMessageBox box(this);
                    box.setIcon(QMessageBox::Warning);
                    box.setWindowTitle(tr("Couldn't launch installer"));
                    box.setTextFormat(Qt::PlainText);
                    box.setText(tr("Quewi couldn't start the installer "
                                   "automatically."));
                    box.setInformativeText(tr(
                        "The installer is in your Downloads folder. "
                        "Click Open folder to find it and double-click "
                        "the .msi to install."));
                    box.setDetailedText(tr(
                        "Windows may prompt for administrator permission "
                        "and warn about an unsigned installer; that's "
                        "expected for now.\n\nA debug log was written to:\n%1")
                        .arg(QDir::toNativeSeparators(logPath)));
                    auto *openBtn = box.addButton(tr("Open folder"),
                                                  QMessageBox::ActionRole);
                    auto *logBtn = box.addButton(tr("Open log"),
                                                 QMessageBox::ActionRole);
                    box.addButton(QMessageBox::Ok);
                    box.exec();
                    if (box.clickedButton() == openBtn) {
                        QDesktopServices::openUrl(
                            QUrl::fromLocalFile(downloadsDir));
                    } else if (box.clickedButton() == logBtn) {
                        QDesktopServices::openUrl(
                            QUrl::fromLocalFile(logPath));
                    }
                }
            }
        });
    connect(installer, &UpdateInstaller::downloadFailed, this,
        [this, prog, installer](QString reason) {   // by value: see above
            UpdateInstaller::logStep(QStringLiteral(
                "runInAppInstall: downloadFailed: %1").arg(reason));
            const auto freeInstaller = qScopeGuard([installer] { installer->deleteLater(); });
            QObject::disconnect(prog, &QProgressDialog::canceled, installer, nullptr);
            prog->close();
            prog->deleteLater();
            QMessageBox::warning(this, tr("Update download failed"),
                tr("Couldn't download the installer:\n%1").arg(reason));
        });
    connect(prog, &QProgressDialog::canceled, installer,
        [installer]{ installer->deleteLater(); });

    installer->download(msiUrl);
}

void MainWindow::importToPad(int row, int col)
{
    if (!m_workspace) return;
    if (m_showMode) {
        statusBar()->showMessage(tr("Show Mode is on — unlock to add sounds."), 4000);
        return;
    }
    if (!ui::MediaImportDialog::confirmDisclaimer(this)) return;

    // Remember WHICH layer the pad is on: the dialog is modal but long, and
    // the board could be flipped by OSC while it's open.
    auto *cart = m_workspace->cart();
    const int layer = cart ? cart->activeLayer() : 0;
    const QString padName = m_cartView ? m_cartView->padDisplayName(row, col)
                                       : tr("pad %1").arg(row + 1);

    ui::MediaImportDialog dlg(mediaImportDir(), this);
    dlg.setPadTarget(padName);
    if (dlg.exec() != QDialog::Accepted) return;
    const QString path = dlg.importedPath();
    if (path.isEmpty() || !m_workspace || !(cart = m_workspace->cart())) return;

    if (cart->activeLayer() != layer && layer < cart->layerCount())
        cart->setActiveLayer(layer);
    // If the pad filled up meanwhile (a drop, a second import), don't
    // replace what's there — the download is still in the media folder.
    if (!cart->cueAt(row, col).isNull()) {
        statusBar()->showMessage(tr("%1 is no longer empty — the download is in %2")
            .arg(padName, QDir::toNativeSeparators(QFileInfo(path).absolutePath())), 6000);
        return;
    }
    auto *cue = onCartFileDropped(row, col, path);
    if (!cue) return;
    statusBar()->showMessage(tr("Imported %1 to %2")
        .arg(QFileInfo(path).fileName(), padName), 4000);
    if (dlg.openEditorAfter()) openAudioEditor(cue);
}

bool MainWindow::event(QEvent *e)
{
    // The dock divider isn't a widget of its own — QMainWindow draws it and
    // gets its mouse events — so a double-click on it lands here. Size the
    // Inspector to show the selected cue's controls in full (within reason:
    // the cue list keeps at least 360 px).
    if (e->type() == QEvent::MouseButtonDblClick && m_inspectorDock && m_inspector
        && m_inspectorDock->isVisible() && !m_inspectorDock->isFloating()) {
        const QPoint p = static_cast<QMouseEvent *>(e)->position().toPoint();
        const QRect dock = m_inspectorDock->geometry();
        const bool onDivider = (std::abs(p.x() - dock.left()) <= 8
                                || std::abs(p.x() - dock.right()) <= 8)
                               && p.y() >= dock.top() && p.y() <= dock.bottom();
        if (onDivider) {
            const int chrome = m_inspectorDock->width() - m_inspector->width();
            const int want = m_inspector->contentWidthHint() + std::max(0, chrome);
            const int maxW = std::max(m_inspectorDock->minimumWidth(), width() - 360);
            resizeDocks({ m_inspectorDock }, { std::clamp(want, 240, maxW) }, Qt::Horizontal);
            return true;
        }
    }
    return QMainWindow::event(e);
}

void MainWindow::convertCue(cues::Cue *cue)
{
    if (!m_workspace || !cue) return;
    if (m_showMode) {
        statusBar()->showMessage(tr("Show Mode is on — unlock to convert cues."), 4000);
        return;
    }
    core::CueList *list = nullptr;
    int row = -1;
    for (const auto &l : m_workspace->cueLists())
        if (const int r = l->rowOf(cue); r >= 0) { list = l.get(); row = r; break; }
    if (!list) return;

    std::unique_ptr<cues::Cue> replacement;
    QString what;
    if (auto *vc = qobject_cast<video::VideoCue *>(cue)) {
        replacement = video::CueConvert::videoToAudio(*vc);
        what = tr("Convert to audio cue");
    } else if (auto *ac = qobject_cast<audio::AudioCue *>(cue);
               ac && video::CueConvert::canConvertToVideo(*ac)) {
        replacement = video::CueConvert::audioToVideo(*ac);
        what = tr("Convert to video cue");
    } else {
        statusBar()->showMessage(tr("Only video cues, and audio cues playing a video "
                                    "file, can be converted."), 4000);
        return;
    }
    // Whatever it's playing would be orphaned (no cue left to stop it).
    if (m_goEngine) m_goEngine->stopCue(cue);

    m_workspace->undoStack()->push(
        new core::ReplaceCueCommand(list, row, std::move(replacement), what));
    auto *now = list->cueAt(row);
    // Decode the sound now: waveform in the Inspector, and ready for GO.
    if (auto *snd = video::VideoCue::audioOf(now)) snd->prepare();
    if (list == m_workspace->activeCueList() && m_model && m_model->rowCount() > row)
        m_cueListView->setCurrentIndex(m_model->index(row, 0));
    if (m_inspector) m_inspector->setCue(now);
    const QString num = now ? QString::number(now->number(), 'f', 2) : QString();
    statusBar()->showMessage(qobject_cast<audio::AudioCue *>(now)
        ? tr("%1 is now an audio cue — Undo, or Convert again, turns it back").arg(num)
        : tr("%1 is a video cue again").arg(num), 5000);
}

void MainWindow::fireSoundboardCue(cues::Cue *c)
{
    if (!m_goEngine || !c || collabBlocksLocalFire()) return;
    // Pads play on the board's chosen output (overriding each cue's own
    // device) and, with "send to mic" on, into the virtual cable as well —
    // or only into the cable if you've chosen not to hear them yourself.
    GoEngine::AudioRoute route((m_workspace && m_workspace->cart())
                                   ? m_workspace->cart()->outputDeviceId() : QByteArray());
    const auto *mic = ui::MicRouting::instance();
    if (mic->enabled() && mic->deviceId() != route.outputDeviceId) {
        if (mic->monitor()) {
            route.mirrorDeviceId     = mic->deviceId();
            route.mirrorGainOffsetDb = mic->sfxGainDb();
        } else {
            route.outputDeviceId = mic->deviceId();
            route.gainOffsetDb   = mic->sfxGainDb();
        }
    }
    m_goEngine->fire(c, route);
}

void MainWindow::applyMicPassthrough()
{
    if (!m_audioEngine) return;
    const auto *mic = ui::MicRouting::instance();
    if (!mic->enabled() || !mic->passthrough() || mic->inputDeviceId().isEmpty()) {
        if (m_audioEngine->liveInputActive()) {
            m_audioEngine->clearLiveInput();
            statusBar()->showMessage(tr("Microphone no longer mixed into the soundboard mic"), 3000);
        }
        return;
    }
    if (m_audioEngine->setLiveInput(mic->inputDeviceId(), mic->deviceId(), mic->inputGainDb()))
        statusBar()->showMessage(tr("Your microphone is now mixed into the soundboard mic"), 3000);
    else
        statusBar()->showMessage(tr("Couldn't mix in the microphone: %1")
                                     .arg(m_audioEngine->lastError()), 6000);
}

cues::Cue *MainWindow::onCartFileDropped(int row, int col, const QString &path)
{
    if (!m_workspace) return nullptr;
    // Soundboard cues live in the dedicated soundboard list so they stay out
    // of the set list (created on first drop if the show has no board yet).
    auto *list = getOrCreateSoundboardList();
    if (!list) return nullptr;

    // Re-use the existing drag-import path that knows how to make a
    // cue from any supported file type, then bind whichever cue id
    // came back to the dropped cart cell.
    // Append explicitly: startRow=-1 would derive the insert row from the
    // cue-LIST view's selection, which is still on the SET LIST while the
    // soundboard tab is showing — so the new cue could land mid-board and
    // cueAt(cueCount()-1) would return the wrong (pre-existing) cue.
    const auto added = insertCuesFromUrls({ QUrl::fromLocalFile(path) },
                                          list->cueCount(), list);
    if (added <= 0) return nullptr;
    auto *newCue = list->cueAt(list->cueCount() - 1);
    if (!newCue) return nullptr;
    if (auto *cart = m_workspace->cart()) {
        cart->setCell(row, col, newCue->id());
    }
    return newCue;
}

void MainWindow::onMidiTrigger(quint8 status, const QByteArray &bytes)
{
    if (bytes.size() < 2) return;
    // Note Off (0x80) and zero-velocity Note On (0x90 with byte 2 == 0)
    // both mean "key released" — ignore so press-then-hold doesn't
    // double-fire when the operator lifts their finger.
    const quint8 high = status & 0xF0;
    if (high == 0x80) return;
    if (high == 0x90 && bytes.size() >= 3 && quint8(bytes[2]) == 0) return;

    // Soundboard: a Note On fires (or MIDI-learns) the matching pad when the
    // cart is the active view — so a Launchpad / pad controller drives it
    // directly. If the board consumes the note, don't also run a transport
    // binding for it.
    if (high == 0x90 && m_cartView && m_centerStack
        && m_centerStack->currentWidget() == m_cartView) {
        if (m_cartView->handleMidiNote(int(quint8(bytes[1])))) return;
    }

    // Match on (status nibble, channel, second byte). Channel 0 is
    // encoded as 0 in the lower nibble; we keep it in the binding key
    // so different controllers on different channels don't clash.
    const QString key = QStringLiteral("%1:%2")
        .arg(int(status), 2, 16, QChar('0'))
        .arg(int(quint8(bytes[1])));

    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    auto fire = [&](const QString &binding, QAction *act) {
        if (!act) return;
        const auto stored = s.value(QStringLiteral("midi/binding/%1").arg(binding))
                              .toString();
        if (stored == key) act->trigger();
    };
    fire(QStringLiteral("go"),      m_actGo);
    fire(QStringLiteral("pause"),   m_actPause);
    fire(QStringLiteral("fadeAll"), m_actFadeAll);
    fire(QStringLiteral("panic"),   m_actPanic);
}

void MainWindow::checkForUpdates(bool manual)
{
    if (!m_updateChecker) {
        m_updateChecker = new UpdateChecker(this);
        connect(m_updateChecker, &UpdateChecker::updateAvailable, this,
            [this](const QString &version, const QString &download,
                   const QString &page, UpdateChecker::Mode /*mode*/)
        {
            QMessageBox box(this);
            box.setWindowTitle(tr("Update available"));
            box.setIcon(QMessageBox::Information);
            box.setText(tr("quewi <b>v%1</b> is available.<br>"
                           "You're running v%2.")
                .arg(version, QStringLiteral(QUEWI_VERSION)));
            // No platform installer attached yet (UpdateChecker no
            // longer falls back to the release-page URL — that just
            // produced a confusing 'file looks incomplete' error
            // because the HTML page is ~200 KB and fails the MSI
            // size floor). Tell the user the truth: CI is still
            // building, and they can either wait or hit the release
            // page to download whatever's there.
            if (download.isEmpty()) {
                box.setInformativeText(tr(
                    "The installer for your platform hasn't been "
                    "attached to the release yet — the build "
                    "pipeline usually finishes within ~10 minutes "
                    "of a tag push. Try again shortly, or open the "
                    "release page to see what's available."));
                auto *notes = box.addButton(tr("Open release page"),
                                            QMessageBox::ActionRole);
                box.addButton(tr("Later"), QMessageBox::RejectRole);
                box.exec();
                if (box.clickedButton() == notes) {
                    QDesktopServices::openUrl(QUrl(page));
                }
                return;
            }
            box.setInformativeText(tr("Install downloads the new version and "
                                       "launches the installer. "
                                       "\"Open in browser\" is "
                                       "available if you'd rather download "
                                       "manually."));
            auto *install = box.addButton(tr("Install update"), QMessageBox::AcceptRole);
            auto *manual  = box.addButton(tr("Open in browser"), QMessageBox::ActionRole);
            auto *notes   = box.addButton(tr("Release notes"),  QMessageBox::HelpRole);
            box.addButton(tr("Later"), QMessageBox::RejectRole);
            box.exec();
            if (box.clickedButton() == install) {
                runInAppInstall(download);
            } else if (box.clickedButton() == manual) {
                QDesktopServices::openUrl(QUrl(download));
            } else if (box.clickedButton() == notes) {
                QDesktopServices::openUrl(QUrl(page));
            }
        });
        connect(m_updateChecker, &UpdateChecker::upToDate, this,
            [this](UpdateChecker::Mode mode) {
                if (mode == UpdateChecker::Mode::Verbose) {
                    QMessageBox::information(this, tr("Up to date"),
                        tr("quewi v%1 is the latest release.")
                            .arg(QStringLiteral(QUEWI_VERSION)));
                }
            });
        connect(m_updateChecker, &UpdateChecker::checkFailed, this,
            [this](const QString &reason, UpdateChecker::Mode mode) {
                if (mode == UpdateChecker::Mode::Verbose) {
                    QMessageBox::warning(this, tr("Update check failed"),
                        tr("Couldn't reach GitHub:\n%1").arg(reason));
                }
                // Silent failures stay quiet — the operator doesn't need
                // a popup if their FOH laptop is offline at boot.
            });
    }
    m_updateChecker->start(manual ? UpdateChecker::Mode::Verbose
                                   : UpdateChecker::Mode::Silent);
}

bool MainWindow::goPreflight()
{
    if (!license::stillValid()) {
        statusBar()->showMessage(tr("quewi needs a valid trial key. Restart quewi to enter one."), 6000);
        return false;
    }
    // A guest's GO is the host's GO: the show runs on the host. (A per-list GO
    // on a guest sends the same plain GO: the host fires ITS list's standby.)
    if (collabGuestJoined()) {
        if (m_collabGuest->canGo()) {
            m_collabGuest->requestGo();
            statusBar()->showMessage(tr("GO sent to the host"), 1500);
        } else {
            statusBar()->showMessage(tr("Only the host can GO (the host can allow guests to)."), 3000);
        }
        return false;
    }
    return true;
}

void MainWindow::onGoRequested()
{
    // A guest's GO goes to the host, naming the guest's own standby.
    if (collabGuestJoined()) {
        collabGuestGo(m_cueListView->nextCue(), m_model ? m_model->cueList() : nullptr, true);
        return;
    }
    if (!goPreflight()) return;
    auto *cue = m_cueListView->nextCue();
    if (!cue) {
        statusBar()->showMessage(tr("No cue to fire"), 2000);
        return;
    }

    m_playheadJumped = false;
    if (m_goEngine) m_goEngine->fire(cue);

    // A zero-pre-wait Goto has already moved the playhead to its target;
    // advancing now would undo the jump.
    if (!m_playheadJumped) advancePlayheadAfter(cue);

    if (auto *upcoming = m_cueListView->nextCue()) {
        if (auto *ac = qobject_cast<audio::AudioCue *>(upcoming)) ac->prepare();
    }
}

void MainWindow::stopSoundboard()
{
    if (!m_workspace || !m_workspace->cart()) return;
    // Only the voices the board's pads own. This used to be a full panic:
    // it killed the main list's audio and blacked out the lighting rig too.
    int stopped = 0;
    for (const auto &id : m_workspace->cart()->allCueIds()) {
        for (const auto &list : m_workspace->cueLists()) {
            for (int r = 0; r < list->cueCount(); ++r) {
                auto *c = list->cueAt(r);
                if (!c || c->id() != id) continue;
                if (auto *ac = qobject_cast<audio::AudioCue *>(c);
                    ac && ac->currentVoiceId() != 0 && m_audioEngine) {
                    m_audioEngine->stop(ac->currentVoiceId(), 0.05);
                    ++stopped;
                } else if (auto *vc = qobject_cast<video::VisualCue *>(c);
                           vc && vc->currentVoiceId() != 0 && m_videoEngine) {
                    m_videoEngine->stop(vc->currentVoiceId());
                    ++stopped;
                }
            }
        }
    }
    statusBar()->showMessage(tr("Soundboard: stopped %1 pad%2")
        .arg(stopped).arg(stopped == 1 ? QString() : QStringLiteral("s")), 2000);
}

void MainWindow::advancePlayheadAfter(cues::Cue *fired)
{
    if (!m_model || !m_goEngine) return;
    // The GoEngine knows the chain: skip every cue the auto-continue /
    // auto-follow chain will fire by itself, a group's children, and
    // disarmed cues. nullptr = nothing left → playhead goes past the end, so
    // a second GO on the last cue no longer fires it again.
    cues::Cue *target = m_goEngine->standbyAfter(fired);
    if (target) {
        for (int r = 0; r < m_model->rowCount(); ++r) {
            if (m_model->cueAt(m_model->index(r, 0)) == target) {
                m_cueListView->setCurrentIndex(m_model->index(r, 0));
                return;
            }
        }
    }
    m_cueListView->setPlayheadPastEnd();
}

// ── Per-list standby and the per-list GO buttons ───────────────────────

void MainWindow::noteVisibleStandby()
{
    auto *list = m_model ? m_model->cueList() : nullptr;
    if (!list || list->kind() != core::CueList::Kind::Normal || !m_cueListView) return;
    if (m_cueListView->isPlayheadPastEnd()) {
        m_listStandby.insert(list->id(), QUuid());
    } else if (auto *c = m_cueListView->currentCue()) {
        m_listStandby.insert(list->id(), c->id());
    }
}

cues::Cue *MainWindow::standbyCueFor(core::CueList *list) const
{
    if (!list) return nullptr;
    // The visible list answers from its live view, exactly as GO does.
    if (m_model && m_model->cueList() == list && m_cueListView)
        return m_cueListView->nextCue();
    int row = 0;
    if (const auto it = m_listStandby.constFind(list->id()); it != m_listStandby.constEnd()) {
        if (it->isNull()) return nullptr;                     // past the end
        for (int r = 0; r < list->cueCount(); ++r)
            if (auto *c = list->cueAt(r); c && c->id() == *it) { row = r; break; }
    }
    for (; row < list->cueCount(); ++row)
        if (auto *c = list->cueAt(row); c && c->isArmed()) return c;
    return nullptr;
}

void MainWindow::setListStandby(core::CueList *list, cues::Cue *standby)
{
    if (!list) return;
    m_listStandby.insert(list->id(), standby ? standby->id() : QUuid());
    if (m_model && m_model->cueList() == list && m_cueListView) {
        if (!standby) { m_cueListView->setPlayheadPastEnd(); return; }
        for (int r = 0; r < m_model->rowCount(); ++r)
            if (m_model->cueAt(m_model->index(r, 0)) == standby) {
                m_cueListView->setCurrentIndex(m_model->index(r, 0));
                return;
            }
    }
}

void MainWindow::restoreListStandby(core::CueList *list)
{
    // The model has just been pointed at `list`: put its playhead back where
    // it was left (row 0 only for a list never visited, or a cue since deleted).
    if (!list || !m_model || !m_cueListView || m_model->rowCount() == 0) return;
    int row = 0;
    if (const auto it = m_listStandby.constFind(list->id()); it != m_listStandby.constEnd()) {
        if (it->isNull()) { m_cueListView->setPlayheadPastEnd(); return; }
        for (int r = 0; r < m_model->rowCount(); ++r)
            if (auto *c = m_model->cueAt(m_model->index(r, 0)); c && c->id() == *it) { row = r; break; }
    }
    m_cueListView->setCurrentIndex(m_model->index(row, 0));
}

void MainWindow::onListGoRequested(const QString &listId)
{
    if (!m_workspace) return;
    core::CueList *list = nullptr;
    for (const auto &l : m_workspace->cueLists())
        if (l->id().toString() == listId) { list = l.get(); break; }
    if (!list || list->kind() != core::CueList::Kind::Normal) return;

    // Same gates as the GO key / button.
    if (!ui::SafeKey::instance()->allows(ui::SafeKey::Action::Go)) {
        statusBar()->showMessage(ui::SafeKey::instance()->blockedMessage(ui::SafeKey::Action::Go), 3000);
        return;
    }
    // The list on screen: this IS the main GO.
    if (m_model && m_model->cueList() == list) { onGoRequested(); return; }

    if (collabGuestJoined()) { collabGuestGo(standbyCueFor(list), list, false); return; }
    if (!goPreflight()) return;
    auto *cue = standbyCueFor(list);
    if (!cue) {
        statusBar()->showMessage(tr("%1: no cue to fire").arg(list->name()), 2000);
        return;
    }
    m_playheadJumped = false;
    if (m_goEngine) m_goEngine->fire(cue);
    // standbyAfter walks the cue's OWN list, so a hidden list advances too.
    if (!m_playheadJumped && m_goEngine) setListStandby(list, m_goEngine->standbyAfter(cue));
    if (auto *upcoming = standbyCueFor(list)) {
        if (auto *ac = qobject_cast<audio::AudioCue *>(upcoming)) ac->prepare();
    }
    refreshListGoStates();
}

void MainWindow::rebuildListGoButtons()
{
    if (!m_transport) return;
    QList<ui::TransportBar::ListGo> rows;
    QString sig;
    if (m_workspace) {
        for (const auto &l : m_workspace->cueLists()) {
            if (l->kind() != core::CueList::Kind::Normal) continue;
            ui::TransportBar::ListGo g;
            g.id = l->id().toString();
            g.name = l->name();
            rows.append(g);
            sig += g.id + QLatin1Char('|') + g.name + QLatin1Char('\n');
        }
    }
    if (sig != m_listGoSignature) {
        m_listGoSignature = sig;
        m_transport->setListGoButtons(rows);
    }
    refreshListGoStates();
}

void MainWindow::refreshListGoStates()
{
    if (!m_transport || !m_workspace) return;
    for (const auto &l : m_workspace->cueLists()) {
        if (l->kind() != core::CueList::Kind::Normal) continue;
        auto *next = standbyCueFor(l.get());
        QString tip;
        if (next) {
            const auto name = next->name().isEmpty() ? next->typeName() : next->name();
            tip = tr("%1: GO fires %2   %3")
                    .arg(l->name(), QString::number(next->number(), 'f', 2), name);
        } else {
            tip = tr("%1: no cue left to fire").arg(l->name());
        }
        m_transport->setListGoState(l->id().toString(), next != nullptr, tip);
    }
}

void MainWindow::applyTransportPrefs()
{
    if (!m_transport) return;
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    for (auto b : ui::TransportBar::allButtons())
        m_transport->setButtonShown(b, s.value(ui::TransportBar::settingsKey(b), true).toBool());
    m_transport->setListGoEnabled(s.value(ui::TransportBar::listGoSettingsKey(), true).toBool());
    const bool hold = s.value(QStringLiteral("transport/holdFadePause"), true).toBool();
    m_transport->setHoldFadeEnabled(hold);
    if (m_showModeView) m_showModeView->setHoldFadeEnabled(hold);
    if (m_goEngine) m_goEngine->setFadePauseSeconds(fadePauseSeconds());
}

double MainWindow::fadePauseSeconds() const
{
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    return std::clamp(s.value(QStringLiteral("transport/fadePauseSeconds"), 2.0).toDouble(), 0.5, 10.0);
}

#if 0
// Removed: legacy dispatch superseded by GoEngine. Kept disabled below
// only to keep the diff small for review; safe to delete.
static void legacy_dispatch_keep_diff_small() {
    quewi::cues::Cue *cue = nullptr;
    if (auto *oscCue = qobject_cast<osc::OscCue *>(cue)) {
        const auto dv = oscCue->destination();
        osc::Destination dest{
            dv.id, dv.name, dv.host, dv.port,
            static_cast<osc::Destination::Transport>(dv.transport)
        };
        if (m_oscEngine->send(dest, oscCue->buildMessage())) {
            statusBar()->showMessage(tr("GO: %1 → %2:%3 %4")
                .arg(QString::number(cue->number(), 'f', 2),
                     dest.host, QString::number(dest.port),
                     oscCue->field(QStringLiteral("address")).toString()),
                2000);
        }
    } else if (auto *audioCue = qobject_cast<audio::AudioCue *>(cue)) {
        audioCue->prepare(); // idempotent; loads file if not already
        auto file = audioCue->audioFile();
        if (!file) {
            statusBar()->showMessage(tr("GO: no file selected"), 3000);
        } else if (file->state() == audio::AudioFile::State::Failed) {
            statusBar()->showMessage(tr("GO: decode failed — %1").arg(file->errorString()), 6000);
        } else if (file->state() == audio::AudioFile::State::Empty
                   || !file->snapshot()) {
            statusBar()->showMessage(tr("GO: audio still decoding — try again in a moment"), 3000);
        } else {
            audio::VoiceParams p;
            p.gainDb = audioCue->gainDb();
            p.fadeInSeconds  = audioCue->fadeInSeconds();
            p.fadeOutSeconds = audioCue->fadeOutSeconds();
            p.trimInSeconds  = audioCue->trimInSeconds();
            p.trimOutSeconds = audioCue->trimOutSeconds();
            p.pan            = audioCue->pan();
            p.loop = audioCue->loop();
            p.outputDeviceId = audioCue->outputDeviceId();
            const auto vid = m_audioEngine->fire(file, p);
            audioCue->setCurrentVoiceId(vid);
            if (vid == 0) {
                statusBar()->showMessage(tr("GO: audio engine failed — %1")
                    .arg(m_audioEngine->lastError()), 5000);
            } else {
                statusBar()->showMessage(tr("GO: ▶ %1 (%2 s)")
                    .arg(cue->name().isEmpty() ? cue->typeName() : cue->name(),
                         QString::number(file->durationSeconds(), 'f', 2)),
                    2000);
            }
        }
    } else if (auto *lightCue = qobject_cast<lighting::LightCue *>(cue)) {
        QHash<int, int> values;
        const auto &chs = lightCue->channels();
        for (auto it = chs.constBegin(); it != chs.constEnd(); ++it) {
            values.insert(it.key(), it.value());
        }
        m_lightingEngine->applyChannels(lightCue->universe(), values);
        statusBar()->showMessage(tr("GO: ⚡ Light U%1 (%2 channels)")
            .arg(lightCue->universe()).arg(values.size()), 2000);
    } else if (auto *lfadeCue = qobject_cast<lighting::LightFadeCue *>(cue)) {
        // Resolve target Light cue.
        auto *list = m_workspace->activeCueList();
        lighting::LightCue *target = nullptr;
        if (list) {
            for (int row = 0; row < list->cueCount(); ++row) {
                auto *c = list->cueAt(row);
                if (c && c->id() == lfadeCue->targetId()) {
                    target = qobject_cast<lighting::LightCue *>(c);
                    break;
                }
            }
        }
        if (!target) {
            statusBar()->showMessage(tr("Light Fade: target not found"), 2000);
        } else {
            QHash<int, int> values;
            const auto &chs = target->channels();
            for (auto it = chs.constBegin(); it != chs.constEnd(); ++it) {
                values.insert(it.key(), it.value());
            }
            m_lightingEngine->fadeChannels(target->universe(), values,
                                           lfadeCue->durationSeconds());
            statusBar()->showMessage(tr("Light Fade: U%1 → %2 channels over %3 s")
                .arg(target->universe()).arg(values.size())
                .arg(lfadeCue->durationSeconds()), 2000);
        }
    } else if (auto *visualCue = qobject_cast<video::VisualCue *>(cue)) {
        const auto p = video::voiceParamsFor(*visualCue);
        visualCue->setCurrentVoiceId(m_videoEngine->fire(p));
        statusBar()->showMessage(tr("GO: ▶ %1 on screen %2")
            .arg(cue->name().isEmpty() ? cue->typeName() : cue->name())
            .arg(visualCue->screenIndex()), 2000);
    } else if (auto *fadeCue = qobject_cast<cues::FadeCue *>(cue)) {
        // Resolve target: must be an AudioCue in the active list.
        auto *list = m_workspace->activeCueList();
        audio::AudioCue *target = nullptr;
        if (list) {
            for (int row = 0; row < list->cueCount(); ++row) {
                auto *c = list->cueAt(row);
                if (c && c->id() == fadeCue->targetId()) {
                    target = qobject_cast<audio::AudioCue *>(c);
                    break;
                }
            }
        }
        if (!target) {
            statusBar()->showMessage(tr("Fade: target not found"), 2000);
        } else if (target->currentVoiceId() == 0) {
            statusBar()->showMessage(tr("Fade: target not playing"), 2000);
        } else if (fadeCue->parameter() == QLatin1String("gainDb")) {
            m_audioEngine->fadeGain(target->currentVoiceId(),
                                    fadeCue->targetValue(),
                                    fadeCue->durationSeconds());
            statusBar()->showMessage(tr("Fade: → %1 dB over %2 s")
                .arg(fadeCue->targetValue())
                .arg(fadeCue->durationSeconds()), 2000);
        }
    } else {
        statusBar()->showMessage(tr("GO: %1 %2")
            .arg(QString::number(cue->number(), 'f', 2), cue->name()), 2000);
    }

    // Advance selection one row forward (or wrap to end if already at the
    // last cue). Pre-load the now-selected audio cue so its file is
    // decoded by the time GO fires next.
    const auto idx = m_cueListView->currentIndex();
    const int curRow = idx.isValid() ? idx.row() : -1;
    const int nextRow = curRow + 1;
    if (nextRow < m_model->rowCount()) {
        m_cueListView->setCurrentIndex(m_model->index(nextRow, 0));
    }
    if (auto *upcoming = m_cueListView->nextCue()) {
        if (auto *ac = qobject_cast<audio::AudioCue *>(upcoming)) ac->prepare();
    }
}
#endif // legacy dispatch

void MainWindow::quitForUpdate()
{
    m_quittingForUpdate = true;
    UpdateInstaller::logStep(QStringLiteral("quitForUpdate: closing quewi"));
    // Unwind any modal dialog first (the Welcome dialog, if the update was
    // started from the startup prompt): QCoreApplication::quit() is a no-op
    // until app.exec() is running, and main() checks isQuittingForUpdate()
    // when the Welcome dialog returns.
    for (QWidget *w : QApplication::topLevelWidgets())
        if (auto *dlg = qobject_cast<QDialog *>(w); dlg && dlg->isVisible())
            dlg->reject();
    QTimer::singleShot(0, qApp, [] { QCoreApplication::quit(); });
    // Belt and braces: the helper waits for this process to exit, so if
    // something still holds quewi open (a window refusing to close, or a
    // hang during shutdown after the event loop has gone), don't strand the
    // update. A plain thread, not a QTimer, so it fires even then. The save
    // question was already asked and answered.
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(15));
        UpdateInstaller::logStep(QStringLiteral(
            "quitForUpdate: still running after 15 s, forcing exit"));
        std::_Exit(0);
    }).detach();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    // Closing for an update: the save question was asked before the
    // installer launched. Asking again here could only strand it.
    if (m_quittingForUpdate) {
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        s.setValue(QStringLiteral("ui/mainGeometry"), saveGeometry());
        s.setValue(QStringLiteral("ui/mainState"),    saveState());
        clearJournal();
        event->accept();
        return;
    }
    // Recording the show: ask first, and stop cleanly so the file is whole.
    if (!confirmStopRecordingOnClose()) { event->ignore(); return; }
    // A guest's show lives on the host: closing just leaves (nothing to save
    // here). Hosting stops with the window.
    if (collabGuestJoined()) {
        m_collabGuest->leave();
        if (m_workspace) m_workspace->markClean();
    }
    if (collabHosting()) {
        // Ask first like any close; only stop hosting if the window really closes.
        if (!maybeSaveChanges()) { event->ignore(); return; }
        m_collabHost->stop();
        if (m_workspace) m_workspace->markClean();
    }
    if (maybeSaveChanges()) {
        // Persist window geometry + dock layout so the next launch
        // restores exactly where the user left things — including
        // a torn-off Inspector on a second monitor.
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        s.setValue(QStringLiteral("ui/mainGeometry"), saveGeometry());
        s.setValue(QStringLiteral("ui/mainState"),    saveState());
        clearJournal();
        event->accept();
    } else {
        event->ignore();
    }
}

void MainWindow::resetLayout()
{
    if (m_inspector) m_inspector->dockAllSections();
    // Discard the persisted geometry/state and put the Inspector back
    // in its default position. Useful when the user has dragged a dock
    // off the visible desktop area on a monitor they no longer have.
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    s.remove(QStringLiteral("ui/mainGeometry"));
    s.remove(QStringLiteral("ui/mainState"));
    if (m_inspectorDock) {
        m_inspectorDock->setFloating(false);
        addDockWidget(Qt::RightDockWidgetArea, m_inspectorDock);
        m_inspectorDock->show();
        m_inspectorDock->resize(420, m_inspectorDock->height());
    }
    if (m_lightingDock) {
        m_lightingDock->setFloating(false);
        addDockWidget(Qt::RightDockWidgetArea, m_lightingDock);
        m_lightingDock->hide();
    }
    resize(1280, 800);
}

// ---------- Stage-manager screens ------------------------------------------

namespace {
QString cueNumberText(double n)
{
    QString s = QString::number(n, 'f', 3);
    while (s.endsWith(QLatin1Char('0'))) s.chop(1);
    if (s.endsWith(QLatin1Char('.'))) s.chop(1);
    return s;
}

ui::ShowCueLine showCueLine(const cues::Cue *c)
{
    ui::ShowCueLine l;
    l.id = c->id();
    l.number = cueNumberText(c->number());
    l.type = c->typeName();
    l.name = c->name().isEmpty() ? l.type : c->name();
    l.notes = c->notes().trimmed();
    l.colour = c->color();
    l.preWaitSeconds = c->preWait();
    l.autoContinue = c->continueMode() == cues::ContinueMode::AutoContinue;
    l.autoFollow   = c->continueMode() == cues::ContinueMode::AutoFollow;
    if (auto *ac = video::VideoCue::audioOf(const_cast<cues::Cue *>(c))) {
        const double in  = ac->trimInSeconds();
        const auto file = ac->audioFile();
        const double dur = file ? file->durationSeconds() : 0.0;
        const double trimOut = ac->trimOutSeconds();
        const double out = trimOut > 0.0 ? (dur > 0.0 ? std::min(trimOut, dur) : trimOut) : dur;
        if (out > in)
            l.durationSeconds = (out - in) - audio::cutSecondsBetween(ac->cuts(), in, out);
        const auto &t = ac->lightTriggers();
        l.lightTriggers = int(std::count_if(t.begin(), t.end(),
                                            [](const audio::LightTrigger &x) { return x.enabled; }));
        // A hit right on the trim-in goes out with the GO: start just before it.
        const auto first = audio::upcomingEdges(t, in - 1e-6, &ac->cuts(), out > 0.0 ? out : -1.0, 1);
        if (!first.empty()) l.firstTriggerSeconds = std::max(0.0, first.front().in);
    }
    return l;
}
} // namespace

ui::ShowSnapshot MainWindow::buildShowSnapshot() const
{
    ui::ShowSnapshot s;
    s.showName = m_currentPath.isEmpty() ? tr("Untitled") : QFileInfo(m_currentPath).completeBaseName();
    auto *list = m_workspace ? m_workspace->activeCueList() : nullptr;
    if (list) {
        s.listName = list->name();
        s.cueCount = list->cueCount();
        cues::Cue *standby = m_cueListView ? m_cueListView->nextCue() : nullptr;
        int row = -1;
        for (int r = 0; r < list->cueCount(); ++r)
            if (list->cueAt(r) == standby) { row = r; break; }
        if (row >= 0) {
            s.position = row + 1;
            s.standby = showCueLine(standby);
            for (int r = row + 1; r < list->cueCount() && s.comingUp.size() < 4; ++r)
                if (auto *c = list->cueAt(r)) s.comingUp.push_back(showCueLine(c));
        }
        if (m_lastFiredCue) s.lastFired = showCueLine(m_lastFiredCue);

        // The Matrix List is up: COMING UP is the merged order — quewi cues
        // with the desk cues that go with them, and desk cues on their own
        // in between. (Hits inside a song stay in the hits region.)
        if (matrixShowing() && standby) {
            const auto &b = m_matrixView->build();
            auto deskText = [](const std::vector<core::matrix::DeskCell> &cells) {
                QStringList t;
                for (const auto &c : cells) {
                    QString one = ui::matrixDeskName(c.cue);
                    if (!c.cue.label.isEmpty()) one += QLatin1Char(' ') + c.cue.label;
                    if (c.missing) one += tr(" (not on the desk)");
                    t << one;
                }
                return t.join(QStringLiteral(" · "));
            };
            const int at = b.rowOfQuewi(standby->id());
            if (at >= 0) {
                s.standby->deskCues = deskText(b.result.rows[size_t(at)].desk);
                s.comingUp.clear();
                for (size_t r = size_t(at) + 1; r < b.result.rows.size() && s.comingUp.size() < 4; ++r) {
                    const auto &mrow = b.result.rows[r];
                    if (mrow.kind == core::matrix::Row::Kind::Quewi) {
                        cues::Cue *c = nullptr;
                        const QUuid id = b.quewi[size_t(mrow.quewiIndex)].id;
                        for (int i = 0; i < list->cueCount() && !c; ++i)
                            if (list->cueAt(i) && list->cueAt(i)->id() == id) c = list->cueAt(i);
                        if (!c) continue;
                        auto line = showCueLine(c);
                        line.deskCues = deskText(mrow.desk);
                        s.comingUp.push_back(std::move(line));
                    } else if (mrow.kind == core::matrix::Row::Kind::Desk && !mrow.desk.empty()) {
                        const auto &d = mrow.desk.front();
                        ui::ShowCueLine line;
                        line.deskOnly = true;
                        line.number = ui::matrixDeskName(d.cue);
                        line.name = d.cue.label.isEmpty() ? tr("Lighting cue") : d.cue.label;
                        line.type = tr("Lights");
                        QStringList notes;
                        if (!d.cue.scene.isEmpty()) notes << tr("Scene: %1").arg(d.cue.scene);
                        if (!d.cue.notes.isEmpty()) notes << d.cue.notes;
                        if (d.missing) notes << tr("not on the desk");
                        line.notes = notes.join(QStringLiteral(" · "));
                        s.comingUp.push_back(std::move(line));
                    }
                }
            }
        }

        // Playing now: songs (audio cues and video soundtracks) with a voice.
        if (m_audioEngine) {
            QHash<quint64, audio::ActiveVoice> voices;
            for (const auto &v : m_audioEngine->activeVoices()) voices.insert(v.id, v);
            for (int r = 0; r < list->cueCount(); ++r) {
                auto *c = list->cueAt(r);
                auto *ac = c ? video::VideoCue::audioOf(c) : nullptr;
                if (!ac) continue;
                const auto it = voices.constFind(ac->currentVoiceId());
                if (it == voices.constEnd() || ac->currentVoiceId() == 0) continue;
                ui::ShowRunningCue run;
                run.cue = showCueLine(c);
                const double in = ac->trimInSeconds();
                run.elapsedSeconds = std::max(0.0, it->positionSeconds - in
                                         - audio::cutSecondsBetween(ac->cuts(), in, it->positionSeconds));
                run.looping = it->loop;
                run.paused = m_audioEngine->isPaused(it->id);
                {
                    using PS = audio::ActiveVoice::PlayState;
                    const auto &ev = ac->playEvents();
                    const auto *e = (it->playEventIndex >= 0 && it->playEventIndex < int(ev.size()))
                                        ? &ev[size_t(it->playEventIndex)] : nullptr;
                    switch (it->playState) {
                    // Short: it shares a line with the time in a narrow column.
                    case PS::Vamping:   run.playState = tr("VAMP · %1").arg(it->playPass + 1); break;
                    case PS::Leaving:   run.playState = tr("LEAVING"); break;
                    case PS::Holding:   run.playState = tr("HOLD"); break;
                    case PS::InSkip:    run.playState = tr("SKIP"); break;
                    case PS::Repeating: run.playState = tr("REPEAT %1/%2").arg(it->playPass + 1)
                                                                       .arg(e ? e->count : 0); break;
                    case PS::Normal:    break;
                    }
                }
                if (!run.looping && run.cue.durationSeconds > 0.0) {
                    run.remainingSeconds = std::max(0.0, run.cue.durationSeconds - run.elapsedSeconds);
                    run.progress = std::clamp(run.elapsedSeconds / run.cue.durationSeconds, 0.0, 1.0);
                }
                // Vamping or held, the time left isn't known.
                if (it->playState == audio::ActiveVoice::PlayState::Vamping
                    || it->playState == audio::ActiveVoice::PlayState::Holding) {
                    run.remainingSeconds = -1.0;
                }
                s.running.push_back(std::move(run));
            }
            std::sort(s.running.begin(), s.running.end(),
                      [](const ui::ShowRunningCue &a, const ui::ShowRunningCue &b) {
                          return a.elapsedSeconds < b.elapsedSeconds;   // newest first
                      });
        }
    }
    if (m_goEngine) {
        const auto events = m_goEngine->playingEvents();
        if (!events.empty()) {
            ui::ShowAdvance a;
            const GoEngine::PlayingEvent *next = nullptr;
            for (const auto &e : events) if (e.advanceable()) { next = &e; break; }
            const auto &shown = next ? *next : events.front();
            a.enabled = next != nullptr;
            using PS = audio::ActiveVoice::PlayState;
            switch (shown.state) {
            case PS::Holding:   a.text = tr("Hold"); break;
            case PS::Vamping:   a.text = tr("Vamp · pass %1").arg(shown.pass + 1); break;
            case PS::Leaving:   a.text = tr("Leaving…"); break;
            case PS::Repeating: a.text = tr("Repeat %1/%2").arg(shown.pass + 1).arg(shown.event.count); break;
            case PS::InSkip:    a.text = tr("Skip"); break;
            case PS::Normal:    a.text = tr("%1 in %2").arg(shown.event.kindName(), ui::showClockText(shown.inSeconds)); break;
            }
            a.reason = shown.describe();
            s.advance = a;
        }
    }
    s.paused = m_goEngine && m_goEngine->isPaused();
    s.fadePaused = m_goEngine && m_goEngine->isFadePaused();
    s.triggersArmed = !m_goEngine || m_goEngine->triggersArmed();
    if (m_goEngine) {
        for (const auto &u : m_goEngine->upcomingTriggers(24)) {
            ui::ShowUpcomingHit h;
            h.triggerId = u.triggerId;
            if (u.owner) {
                h.cueNumber = cueNumberText(u.owner->number());
                h.cueName = u.owner->name().isEmpty() ? u.owner->typeName() : u.owner->name();
            }
            h.name = u.name;
            h.does = u.does;
            h.inSeconds = u.inSeconds;
            h.exit = u.exit;
            h.paused = u.paused;
            s.hits.push_back(std::move(h));
        }
    }

    if (matrixShowing()) {
        const auto t = m_matrixView->goLightsTarget();
        ui::ShowLightsGo g;
        g.enabled = t.ok;
        // Two lines: the column is narrow.
        g.text = t.ok ? tr("GO Lights  %1").arg(t.number) + (t.label.isEmpty() ? QString() : QStringLiteral("\n") + t.label)
                      : tr("GO Lights");
        g.reason = t.ok ? tr("Fire LX %1 on the desk (Ctrl+Shift+G)").arg(t.number) : t.reason;
        const auto b = m_matrixView->backTarget();
        g.backEnabled = b.ok;
        g.backText = b.ok ? tr("◀ Back  %1").arg(b.number) : tr("◀ Back");
        g.backReason = b.ok ? tr("Back to LX %1 %2 (Ctrl+Shift+B)").arg(b.number, b.label).trimmed() : b.reason;
        g.stopReason = m_matrixView->stopReason();
        g.stopEnabled = g.stopReason.isEmpty();
        if (g.stopEnabled) g.stopReason = tr("Press the desk's Stop key");
        s.lightsGo = g;
    }

    const auto &desk = m_deskSeen;
    s.desk.deskName = desk.typeName();
    if (desk.type != core::LightingDesk::Type::Eos) {
        s.desk.detail = tr("Only ETC Eos desks report what they're doing");
    } else if (!desk.feedback) {
        s.desk.detail = tr("Turned off in Lighting Desk settings");
    } else if (m_eosFeedback) {
        const auto *fb = m_eosFeedback;
        using L = ui::ShowDeskStatus::Link;
        switch (fb->link()) {
        case osc::EosFeedback::Link::Off:        s.desk.link = L::Off; break;
        case osc::EosFeedback::Link::Connecting: s.desk.link = L::Connecting; break;
        case osc::EosFeedback::Link::Live:       s.desk.link = L::Live; break;
        case osc::EosFeedback::Link::Failed:     s.desk.link = L::Failed; break;
        }
        s.desk.address = QStringLiteral("%1:%2").arg(fb->host()).arg(fb->port());
        s.desk.detail = fb->detail();
        s.desk.showName = fb->showName();
        s.desk.activeList = fb->active().list;
        s.desk.activeCue = fb->active().cue;
        s.desk.activeLabel = fb->active().label;
        s.desk.activeTime = fb->active().time;
        s.desk.activeProgress = fb->activeProgress();
        s.desk.pendingList = fb->pending().list;
        s.desk.pendingCue = fb->pending().cue;
        s.desk.pendingLabel = fb->pending().label;
        s.desk.blind = fb->blind();
    }
    return s;
}

void MainWindow::syncDeskFeedback(bool force)
{
    const auto desk = core::LightingDesk::load();
    if (!force && desk == m_deskSeen) return;
    m_deskSeen = desk;
    if (m_matrixView)
        m_matrixView->setDeskInfo(desk.type == core::LightingDesk::Type::Eos, QStringLiteral("ETC Eos"));
    if (!m_eosFeedback) return;
    if (desk.type == core::LightingDesk::Type::Eos && desk.feedback)
        m_eosFeedback->start(desk.host, desk.feedbackPort);
    else
        m_eosFeedback->stop();
}

// ---------- Drag and drop ------------------------------------------------

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void MainWindow::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    const auto urls = event->mimeData()->urls();
    if (urls.isEmpty()) return;

    // Single .quewi file → open as show (with the usual save-changes prompt).
    if (urls.size() == 1) {
        const auto path = urls.first().toLocalFile();
        if (path.endsWith(QStringLiteral(".quewi"), Qt::CaseInsensitive)) {
            event->acceptProposedAction();
            if (!maybeSaveChanges()) return;
            loadShowFromPath(path);
            return;
        }
        // A recorded take opens in its own window; the show stays as it is.
        if (path.endsWith(QStringLiteral(".quewirec"), Qt::CaseInsensitive)) {
            event->acceptProposedAction();
            openRecording(path);
            return;
        }
    }

    // Otherwise build cues from each URL.
    const int created = insertCuesFromUrls(urls);
    if (created > 0) {
        statusBar()->showMessage(tr("Added %1 cue%2 from drop")
            .arg(created).arg(created == 1 ? QString() : QStringLiteral("s")), 2500);
    } else {
        statusBar()->showMessage(tr("No supported file types in drop"), 2500);
    }
    event->acceptProposedAction();
}

int MainWindow::insertCuesFromUrls(const QList<QUrl> &urls, int startRow,
                                   core::CueList *targetList)
{
    auto *list = targetList ? targetList
                            : (m_workspace ? m_workspace->activeCueList() : nullptr);
    if (!list) return 0;

    // Pads on the soundboard play audio only — an AV file (e.g. .webm) bound
    // to a pad must become an AudioCue, not a VideoCue that opens a black
    // video window. Covers every soundboard import path (drop, picker, …).
    const bool audioOnly = list->kind() == core::CueList::Kind::Soundboard;

    int insertRow;
    if (startRow >= 0) {
        insertRow = std::min(startRow, list->cueCount());
    } else {
        const auto sel = m_cueListView->currentIndex();
        insertRow = sel.isValid() ? sel.row() + 1 : list->cueCount();
    }
    int created = 0;
    int firstNewRow = -1;

    for (const auto &url : urls) {
        const auto path = url.toLocalFile();
        if (path.isEmpty()) continue;

        auto cue = cueFromFile(path, audioOnly);
        if (!cue) continue;

        cue->setField(QStringLiteral("number"), static_cast<double>(insertRow + 1));
        // Capture as raw pointer — InsertCueCommand takes ownership but we
        // want to call prepare() after the cue is parented to the list.
        auto *raw = cue.get();
        m_workspace->undoStack()->push(
            new core::InsertCueCommand(list, insertRow, std::move(cue)));

        if (auto *audioCue = qobject_cast<audio::AudioCue *>(raw)) {
            audioCue->prepare();
        }

        if (firstNewRow < 0) firstNewRow = insertRow;
        ++insertRow;
        ++created;
    }

    // Only move the cue-list selection when inserting into the list the
    // view is actually showing (a soundboard-targeted drop must not yank
    // the visible set-list selection).
    if (firstNewRow >= 0 && firstNewRow < m_model->rowCount()
        && list == (m_workspace ? m_workspace->activeCueList() : nullptr)) {
        m_cueListView->setCurrentIndex(m_model->index(firstNewRow, 0));
    }
    return created;
}

std::unique_ptr<cues::Cue> MainWindow::cueFromFile(const QString &path, bool audioOnly)
{
    static const QStringList audioExts = {
        QStringLiteral("wav"),  QStringLiteral("mp3"),  QStringLiteral("flac"),
        QStringLiteral("aiff"), QStringLiteral("aif"),  QStringLiteral("ogg"),
        QStringLiteral("m4a"),  QStringLiteral("opus"), QStringLiteral("aac"),
        QStringLiteral("wma"),  QStringLiteral("oga"),
    };
    // Recognised but not yet implemented — flagged for the user so they
    // know quewi *saw* the drop but the cue type isn't wired yet.
    static const QStringList videoExts = {
        QStringLiteral("mp4"), QStringLiteral("mov"), QStringLiteral("mkv"),
        QStringLiteral("avi"), QStringLiteral("webm"), QStringLiteral("m4v"),
    };
    static const QStringList imageExts = {
        QStringLiteral("png"),  QStringLiteral("jpg"), QStringLiteral("jpeg"),
        QStringLiteral("gif"),  QStringLiteral("bmp"), QStringLiteral("tiff"),
        QStringLiteral("webp"),
    };

    const QFileInfo info(path);
    const QString ext = info.suffix().toLower();
    const QString stem = info.completeBaseName();

    // Audio-only mode (soundboard pads): route any AV container — audio OR
    // video extension — through the AudioCue path. QAudioDecoder demuxes the
    // container and decodes the audio stream regardless of a video track, so a
    // .webm/.mp4 pad plays its sound with no video surface.
    if (audioOnly && (audioExts.contains(ext) || videoExts.contains(ext))) {
        auto cue = std::make_unique<audio::AudioCue>();
        cue->setField(QStringLiteral("name"), stem);
        cue->setField(QStringLiteral("filePath"), path);
        return cue;
    }

    if (audioExts.contains(ext)) {
        auto cue = std::make_unique<audio::AudioCue>();
        cue->setField(QStringLiteral("name"), stem);
        cue->setField(QStringLiteral("filePath"), path);
        return cue;
    }

    if (videoExts.contains(ext)) {
        auto cue = std::make_unique<video::VideoCue>();
        cue->setField(QStringLiteral("name"), stem);
        cue->setField(QStringLiteral("filePath"), path);
        return cue;
    }
    if (imageExts.contains(ext)) {
        auto cue = std::make_unique<video::ImageCue>();
        cue->setField(QStringLiteral("name"), stem);
        cue->setField(QStringLiteral("filePath"), path);
        return cue;
    }

    return nullptr;
}

// ---------- OSC remote API -----------------------------------------------
//
// Public addresses (full spec in docs/osc-control/reference.md):
//
//   /quewi/go               (no args)            — fire next cue (= space)
//   /quewi/panic            (no args)            — stop everything
//   /quewi/stop             (no args)            — alias for panic
//   /quewi/pause            (no args)            — soft pause
//   /quewi/cue/select <num> (float)              — select cue by number
//   /quewi/cue/start  <num> (float)              — fire that specific cue
//   /quewi/cue/stop   <num> (float)              — stop the engine voice
//                                                  bound to that cue
//   /quewi/heartbeat        (no args)            — no-op, useful for
//                                                  remote connection check

QString MainWindow::cueToJsonString(const cues::Cue *c)
{
    if (!c) return QString();
    QJsonObject o = c->toPayload();
    // Common fields aren't in toPayload by convention — add them
    // explicitly so the remote sees one self-contained record.
    o.insert(QStringLiteral("id"), c->id().toString());
    o.insert(QStringLiteral("number"), c->number());
    o.insert(QStringLiteral("name"), c->name());
    o.insert(QStringLiteral("type"), c->typeKey());
    o.insert(QStringLiteral("preWait"), c->preWait());
    o.insert(QStringLiteral("postWait"), c->postWait());
    o.insert(QStringLiteral("notes"), c->notes());
    o.insert(QStringLiteral("armed"), c->isArmed());
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

cues::Cue *MainWindow::audioCueForVoice(core::CueList *list, quint64 voiceId)
{
    if (!list || voiceId == 0) return nullptr;
    for (int r = 0; r < list->cueCount(); ++r) {
        // An audio cue, or a video cue whose soundtrack this is.
        if (auto *ac = video::VideoCue::audioOf(list->cueAt(r));
            ac && ac->currentVoiceId() == voiceId) {
            return list->cueAt(r);
        }
    }
    return nullptr;
}

void MainWindow::registerOscRemoteHandlers()
{
    auto sub = [this](const QString &pattern, auto &&fn) {
        m_oscEngine->subscribe(pattern, std::forward<decltype(fn)>(fn));
    };

    sub("/quewi/go", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{ onGoRequested(); }, Qt::QueuedConnection);
    });
    // Remote panic/stop go through the GoEngine exactly like the keyboard
    // Panic. They used to stop the output engines directly, so pending
    // pre-waits and auto-follow chains survived and fired afterwards.
    sub("/quewi/panic", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{
            if (m_goEngine) m_goEngine->cancelAll(0.05);
            m_pendingLinkFires.clear();
            statusBar()->showMessage(tr("PANIC: remote OSC"), 2000);
        }, Qt::QueuedConnection);
    });
    sub("/quewi/stop", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{
            if (m_goEngine) m_goEngine->cancelAll(0.05);
            m_pendingLinkFires.clear();
        }, Qt::QueuedConnection);
    });
    // /quewi/pause and /quewi/resume drive the same real pause as the
    // transport Pause button: voices keep their position, pending pre-waits
    // and continues freeze, and resume picks everything back up.
    sub("/quewi/pause", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{
            if (m_goEngine) m_goEngine->pauseAll();
            statusBar()->showMessage(tr("Paused via OSC"), 2000);
        }, Qt::QueuedConnection);
    });
    // /quewi/fadePause [seconds] fades the music out and pauses; /quewi/fadeResume
    // [seconds] resumes and fades it back up. Same as holding Fade All.
    sub("/quewi/fadePause", [this](const osc::Message &m) {
        const double dur = osc::firstNumber(m).value_or(fadePauseSeconds());
        QMetaObject::invokeMethod(this, [this, dur]{
            if (m_goEngine) m_goEngine->fadeOutAndPause(dur);
            statusBar()->showMessage(tr("Fade & Pause via OSC"), 2000);
        }, Qt::QueuedConnection);
    });
    sub("/quewi/fadeResume", [this](const osc::Message &m) {
        const double dur = osc::firstNumber(m).value_or(fadePauseSeconds());
        QMetaObject::invokeMethod(this, [this, dur]{
            if (m_goEngine) m_goEngine->fadeInAndResume(dur);
            statusBar()->showMessage(tr("Fade In & Resume via OSC"), 2000);
        }, Qt::QueuedConnection);
    });
    sub("/quewi/resume", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{
            if (m_goEngine) m_goEngine->resumeAll();
            statusBar()->showMessage(tr("Resumed via OSC"), 2000);
        }, Qt::QueuedConnection);
    });

    // ── Soundboard (cart) ───────────────────────────────────────────
    // Fire a pad by flat row-major index, or by explicit row + column:
    //   /quewi/cart/fire  i(index)
    //   /quewi/cart/fire  i(row) i(col)
    sub("/quewi/cart/fire", [this](const osc::Message &m) {
        if (m.args.empty()) return;
        const auto a0 = osc::toNumber(m.args[0]);
        const auto a1 = m.args.size() >= 2 ? osc::toNumber(m.args[1]) : std::nullopt;
        if (!a0) return;
        const int x = int(*a0);
        const int y = a1 ? int(*a1) : -1;
        QMetaObject::invokeMethod(this, [this, x, y]{
            if (!m_cartView) return;
            if (y >= 0) m_cartView->firePadAt(x, y);
            else        m_cartView->firePadIndex(x);
        }, Qt::QueuedConnection);
    });
    // Stop everything the board started — and only that.
    sub("/quewi/cart/stop", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{ stopSoundboard(); },
                                  Qt::QueuedConnection);
    });
    // Bring the soundboard to the front (selects its tab, creating one if
    // the show has no board yet).
    sub("/quewi/cart/show", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{ addSoundboardTab(); },
                                  Qt::QueuedConnection);
    });

    sub("/quewi/cue/select", [this](const osc::Message &m) {
        const auto numOpt = osc::firstNumber(m);
        if (!numOpt) return;
        const double num = *numOpt;
        QMetaObject::invokeMethod(this, [this, num]{ selectCueByNumber(num); },
                                  Qt::QueuedConnection);
    });
    sub("/quewi/cue/start", [this](const osc::Message &m) {
        const auto numOpt = osc::firstNumber(m);
        if (!numOpt) return;
        const double num = *numOpt;
        QMetaObject::invokeMethod(this, [this, num]{ fireCueByNumber(num); },
                                  Qt::QueuedConnection);
    });
    sub("/quewi/cue/stop", [this](const osc::Message &m) {
        const auto numOpt = osc::firstNumber(m);
        if (!numOpt) return;
        const double num = *numOpt;
        QMetaObject::invokeMethod(this, [this, num]{
            auto *list = m_workspace ? m_workspace->activeCueList() : nullptr;
            if (!list) return;
            for (int row = 0; row < list->cueCount(); ++row) {
                if (auto *c = list->cueAt(row); c && sameCueNumber(c->number(), num)) {
                    if (auto *ac = qobject_cast<audio::AudioCue *>(c); ac && ac->currentVoiceId()) {
                        m_audioEngine->stop(ac->currentVoiceId());
                    }
                    break;
                }
            }
        }, Qt::QueuedConnection);
    });
    sub("/quewi/heartbeat", [](const osc::Message &) {});

    // ============================================================
    // Remote API v2 — query / subscribe / push
    // ============================================================
    //
    // Address scheme (full spec in docs/osc-control/reference.md):
    //
    //   Queries (peer sends, server replies on /quewi/reply/...):
    //     /quewi/query/version          → reply (s)
    //     /quewi/query/showName         → reply (s)
    //     /quewi/query/cueLists         → reply (s s s s …)  id, name pairs
    //     /quewi/query/cues             → reply (s) — JSON array of every
    //                                       cue in the active list
    //     /quewi/query/cue <number f>   → reply (s) — JSON of one cue
    //
    //   Subscribe / unsubscribe (reply target = packet's source):
    //     /quewi/subscribe   [pattern s]   — default "/quewi/notify/*"
    //     /quewi/unsubscribe [pattern s]
    //
    //   Field setters (per cue, by number):
    //     /quewi/cue/<num>/set/<field> <value>
    //
    // Subscribers receive pushes on:
    //     /quewi/notify/cue/state <cueId s> <state s>
    //     /quewi/notify/cue/changed <cueId s> <json s>
    //     /quewi/notify/cue/added <cueId s> <row i>
    //     /quewi/notify/cue/removed <cueId s>
    //     /quewi/notify/cueList/active <listId s> <name s>
    //     /quewi/notify/workspace/changed

    // Helper: reply to whoever sent the current packet. UDP only for
    // now — TCP/WS reply would need the original socket pointer, which
    // the engine doesn't surface yet (Phase 7).
    auto replyToSender = [this](const QString &address,
                                std::vector<osc::Argument> args) {
        osc::Destination d;
        d.host = m_oscEngine->lastSenderHost();
        d.port = m_oscEngine->lastSenderPort();
        d.transport = osc::Destination::Udp;
        osc::Message msg;
        msg.address = address;
        msg.args = std::move(args);
        m_oscEngine->sendReply(d, msg);
    };

    // Helper: serialise a cue + its payload to a JSON string suitable
    // for transport as a single OSC string argument.

    sub("/quewi/query/version", [this, replyToSender](const osc::Message &) {
        replyToSender(QStringLiteral("/quewi/reply/version"),
            { osc::Argument::s(QStringLiteral(QUEWI_VERSION)) });
    });

    // What the user actually sees in the window title bar. Picks the
    // file name (if a show is open) over Workspace::name(), which
    // tends to stay at the "Untitled Show" default unless explicitly
    // set in Preferences — and that mismatch had remotes reporting
    // "Untitled show" for every loaded file regardless of the actual
    // filename on disk.
    auto displayShowName = [this]() -> QString {
        if (!m_currentPath.isEmpty()) {
            return QFileInfo(m_currentPath).completeBaseName();
        }
        const QString wsName = m_workspace ? m_workspace->name() : QString();
        if (!wsName.isEmpty()) return wsName;
        return tr("Untitled");
    };

    sub("/quewi/query/showName",
        [this, replyToSender, displayShowName](const osc::Message &) {
        replyToSender(QStringLiteral("/quewi/reply/showName"),
            { osc::Argument::s(displayShowName()) });
    });

    sub("/quewi/query/cueLists", [this, replyToSender](const osc::Message &) {
        std::vector<osc::Argument> args;
        if (m_workspace) {
            for (const auto &up : m_workspace->cueLists()) {
                args.push_back(osc::Argument::s(up->id().toString()));
                args.push_back(osc::Argument::s(up->name()));
            }
        }
        replyToSender(QStringLiteral("/quewi/reply/cueLists"), std::move(args));
    });

    // (See MainWindow::activeOscList — single source of truth used
    // by every OSC handler that needs "the cue list the operator is
    // actually looking at." Defined as a method so all lambda
    // captures of `this` can call it without a separate capture.)

    sub("/quewi/query/cues",
        [this, replyToSender](const osc::Message &) {
        QJsonArray arr;
        if (auto *list = activeOscList()) {
            for (int r = 0; r < list->cueCount(); ++r) {
                if (auto *c = list->cueAt(r)) {
                    arr.append(QJsonDocument::fromJson(
                        cueToJsonString(c).toUtf8()).object());
                }
            }
        }
        const QString fullJson = QString::fromUtf8(
            QJsonDocument(arr).toJson(QJsonDocument::Compact));

        // UDP datagrams have a practical ~64 KB ceiling — and most
        // network stacks reject single packets above ~9 KB even
        // though IP fragmentation theoretically allows more. A
        // show with a few hundred cues easily blows past that as
        // a single JSON blob, and the QUdpSocket return value
        // surfaces as 'OSC datagram was too large to send' in the
        // engine's error signal.
        //
        // Small replies still ship as one /quewi/reply/cues (s)
        // message (existing on-the-wire behaviour, all remotes
        // already speak it). Large replies are split into
        // /quewi/reply/cues/chunk (i i s) — chunk index, total
        // chunks, partial JSON. Remotes concatenate chunks in
        // order (0..total-1) and parse the assembled string.
        //
        // Slicing happens at the QString level (UTF-16 code units),
        // not raw UTF-8 bytes, so we can't cut a multi-byte UTF-8
        // sequence in half — the OSC codec re-encodes each slice
        // to valid UTF-8 before it goes on the wire.
        //
        // Safe-payload sizing: 16 K code units per chunk gives
        // ~16-48 KB UTF-8 bytes after encoding (worst case for
        // BMP text). Leaves headroom under typical 64 KB UDP
        // ceilings even after OSC envelope overhead.
        constexpr int kSingleMessageMax = 16 * 1024;
        constexpr int kChunkPayloadSize = 16 * 1024;

        if (fullJson.size() <= kSingleMessageMax) {
            replyToSender(QStringLiteral("/quewi/reply/cues"),
                { osc::Argument::s(fullJson) });
        } else {
            const int total = (fullJson.size() + kChunkPayloadSize - 1)
                              / kChunkPayloadSize;
            for (int i = 0; i < total; ++i) {
                const QString slice = fullJson.mid(
                    i * kChunkPayloadSize, kChunkPayloadSize);
                replyToSender(
                    QStringLiteral("/quewi/reply/cues/chunk"),
                    { osc::Argument::i(i),
                      osc::Argument::i(total),
                      osc::Argument::s(slice) });
            }
        }
    });

    sub("/quewi/query/cue",
        [this, replyToSender](const osc::Message &m) {
        const auto numOpt = osc::firstNumber(m);
        if (!numOpt) return;
        const double num = *numOpt;
        auto *list = activeOscList();
        if (!list) return;
        for (int r = 0; r < list->cueCount(); ++r) {
            if (auto *c = list->cueAt(r); c && sameCueNumber(c->number(), num)) {
                replyToSender(QStringLiteral("/quewi/reply/cue"),
                    { osc::Argument::s(cueToJsonString(c)) });
                return;
            }
        }
    });

    // ────────────────────────────────────────────────────────────
    // /quewi/query/playingCues
    //
    // Reply: /quewi/reply/playingCues  s  (JSON array)
    //   [ { id, type, number, state }, ... ]
    //
    // state ∈ { "playing", "paused", "fading-out" } today; only
    // audio cues report state right now because the audio engine
    // has the cleanest active-voice model. Light fades and video
    // playback will join as their engines surface per-cue
    // running state — keep that future in mind when consuming.
    //
    // Designed so a remote that just reconnected can rebuild its
    // "now playing" view without replaying the notification stream.
    // ────────────────────────────────────────────────────────────
    // /quewi/query/transport → /quewi/reply/transport s (JSON)
    //   { paused, fadePaused }   fadePaused = fading out to a pause, or paused by it
    sub("/quewi/query/transport", [this, replyToSender](const osc::Message &) {
        const QJsonObject o{
            { QStringLiteral("paused"),     m_goEngine && m_goEngine->isPaused() },
            { QStringLiteral("fadePaused"), m_goEngine && m_goEngine->isFadePaused() } };
        replyToSender(QStringLiteral("/quewi/reply/transport"),
            { osc::Argument::s(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))) });
    });
    sub("/quewi/query/playingCues",
        [this, replyToSender](const osc::Message &) {
        QJsonArray arr;
        if (m_audioEngine && m_workspace) {
            auto *list = m_workspace->activeCueList();
            const auto voices = m_audioEngine->activeVoices();
            for (const auto &v : voices) {
                // Match voice to its owning cue via currentVoiceId
                // — set at fire() time, cleared on voiceFinished.
                cues::Cue *owner = audioCueForVoice(list, v.id);
                if (!owner) continue;
                QJsonObject o;
                o.insert(QStringLiteral("id"), owner->id().toString());
                o.insert(QStringLiteral("type"), owner->typeKey());
                o.insert(QStringLiteral("number"), owner->number());
                o.insert(QStringLiteral("state"),
                    m_audioEngine->isPaused(v.id)
                        ? QStringLiteral("paused")
                        : QStringLiteral("playing"));
                o.insert(QStringLiteral("gainDb"), v.gainDb);
                o.insert(QStringLiteral("position"), v.positionSeconds);
                arr.append(o);
            }
        }
        const QString json = QString::fromUtf8(
            QJsonDocument(arr).toJson(QJsonDocument::Compact));
        replyToSender(QStringLiteral("/quewi/reply/playingCues"),
            { osc::Argument::s(json) });
    });

    // Subscribe / unsubscribe — peer wants notifications. Subscriber
    // identity = host:port of the source UDP packet. Optional first
    // arg is the address pattern (default "/quewi/notify/*").
    sub("/quewi/subscribe", [this, replyToSender](const osc::Message &m) {
        QString pattern = QStringLiteral("/quewi/notify/*");
        if (!m.args.empty() && m.args.front().tag == osc::Argument::Tag::String) {
            pattern = std::get<QString>(m.args.front().value);
        }
        const QString host = m_oscEngine->lastSenderHost();
        const quint16 port = m_oscEngine->lastSenderPort();
        // Dedup by host:port + pattern
        for (const auto &s : m_oscSubscribers) {
            if (s.host == host && s.port == port && s.pattern == pattern)
                return;
        }
        m_oscSubscribers.push_back({ host, port, pattern });
        statusBar()->showMessage(
            tr("OSC subscriber: %1:%2 → %3").arg(host).arg(port).arg(pattern),
            2500);
        // If audio is already playing when the remote subscribes,
        // start (or keep running) the 4 Hz playback heartbeat so the
        // new subscriber sees progress immediately instead of waiting
        // for the next cue fire to kick the timer.
        maybeStartPlaybackPush();
        // Confirmation reply — handles the "did my subscribe packet
        // make it?" question without forcing the remote to wait for
        // the first notify event (which might be hours away on a
        // pre-show cue list). Pattern echoes the value the server
        // actually registered (with default substituted if blank);
        // count is the total number of distinct (host, port, pattern)
        // entries currently in the subscribers list, so a remote can
        // surface "subscribed (3 active)" status.
        replyToSender(QStringLiteral("/quewi/reply/subscribe"),
            { osc::Argument::s(pattern),
              osc::Argument::i(static_cast<int>(m_oscSubscribers.size())) });
    });
    sub("/quewi/unsubscribe", [this](const osc::Message &m) {
        const QString host = m_oscEngine->lastSenderHost();
        const quint16 port = m_oscEngine->lastSenderPort();
        QString pattern;
        if (!m.args.empty() && m.args.front().tag == osc::Argument::Tag::String) {
            pattern = std::get<QString>(m.args.front().value);
        }
        m_oscSubscribers.erase(std::remove_if(m_oscSubscribers.begin(),
            m_oscSubscribers.end(),
            [&](const OscSubscriberRec &s) {
                return s.host == host && s.port == port
                    && (pattern.isEmpty() || s.pattern == pattern);
            }), m_oscSubscribers.end());
    });

    // ============================================================
    // Remote API v3 — engine targeting, cue editing, workspace ops
    // ============================================================

    // Per-engine stops. /quewi/stop and /quewi/panic kill everything;
    // these let a controller blackout lights without cutting audio,
    // or freeze video while music plays through.
    sub("/quewi/lighting/blackout", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{
            if (m_lightingEngine) m_lightingEngine->blackout();
            statusBar()->showMessage(tr("Lighting blackout via OSC"), 2000);
        }, Qt::QueuedConnection);
    });
    sub("/quewi/video/stop", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{
            if (m_videoEngine) m_videoEngine->stopAll();
            statusBar()->showMessage(tr("Video stop via OSC"), 2000);
        }, Qt::QueuedConnection);
    });

    // Graceful fade-outs per engine. Takes a duration in seconds
    // (float / double / int — any numeric tag). Lighting fades all
    // active DMX channels to 0; video animates layer opacity to 0
    // then stops; audio uses stopAll(seconds) which respects each
    // voice's per-voice gain ramp.
    auto extractSeconds = [](const osc::Message &m, double fallback) -> double {
        return osc::firstNumber(m).value_or(fallback);
    };

    sub("/quewi/lighting/fadeOut", [this, extractSeconds](const osc::Message &m) {
        const double dur = extractSeconds(m, 2.0);
        QMetaObject::invokeMethod(this, [this, dur]{
            if (m_lightingEngine) m_lightingEngine->fadeOutAll(dur);
            statusBar()->showMessage(
                tr("Lighting fade-out over %1 s via OSC").arg(dur, 0, 'f', 2),
                2000);
        }, Qt::QueuedConnection);
    });
    sub("/quewi/video/fadeOut", [this, extractSeconds](const osc::Message &m) {
        const double dur = extractSeconds(m, 1.0);
        QMetaObject::invokeMethod(this, [this, dur]{
            if (m_videoEngine) m_videoEngine->fadeOutAll(dur);
            statusBar()->showMessage(
                tr("Video fade-out over %1 s via OSC").arg(dur, 0, 'f', 2),
                2000);
        }, Qt::QueuedConnection);
    });
    // /quewi/fadeAll — soft stop everything in one duration window.
    // Audio, lighting, and video all ramp to silent / black / empty
    // over the same number of seconds. The headline 'one button =
    // graceful stop' control for remotes.
    sub("/quewi/fadeAll", [this, extractSeconds](const osc::Message &m) {
        const double dur = extractSeconds(m, 2.0);
        QMetaObject::invokeMethod(this, [this, dur]{
            // Same path as the Fade All button: also cancels pending pre-waits
            // and auto-continues, so nothing fires after the fade.
            if (m_goEngine) m_goEngine->fadeAll(dur);
            m_pendingLinkFires.clear();
            statusBar()->showMessage(
                tr("Fade all over %1 s via OSC").arg(dur, 0, 'f', 2),
                2000);
        }, Qt::QueuedConnection);
    });

    // Active cue list — controller can rotate between named lists.
    // Argument may be a UUID string OR a name; UUID wins on tie.
    sub("/quewi/cueList/select", [this](const osc::Message &m) {
        if (m.args.empty()) return;
        if (m.args.front().tag != osc::Argument::Tag::String) return;
        const QString key = std::get<QString>(m.args.front().value);
        QMetaObject::invokeMethod(this, [this, key]{
            if (!m_workspace) return;
            const QUuid asId(key);
            core::CueList *target = nullptr;
            for (const auto &up : m_workspace->cueLists()) {
                if ((!asId.isNull() && up->id() == asId) || up->name() == key) {
                    target = up.get();
                    break;
                }
            }
            // Only a normal cue list can be the GO list — selecting the
            // soundboard or a mix list here used to make pad / DCA cues the
            // set list.
            if (target && target->kind() == core::CueList::Kind::Normal) {
                m_workspace->setActiveCueList(target);
                rebuildListTabs();
                selectListTab(target);
            }
        }, Qt::QueuedConnection);
    });

    // Cue add. Arg 0 = type key string (see docs/osc-control/reference.md for
    // the full list: audio, memo, osc, fade, group, wait, light,
    // light-fade, video, image, text, midi, msc, start, stop, goto,
    // pause, load, reset, devamp).
    // Optional arg 1 = cue number (float). Optional arg 2 = display name.
    sub("/quewi/cue/add", [this](const osc::Message &m) {
        if (m.args.empty() || m.args.front().tag != osc::Argument::Tag::String) return;
        const QString typeKey = std::get<QString>(m.args.front().value);
        double number = -1.0;
        QString name;
        if (m.args.size() > 1) {
            number = osc::toNumber(m.args[1]).value_or(-1.0);
        }
        if (m.args.size() > 2 && m.args[2].tag == osc::Argument::Tag::String) {
            name = std::get<QString>(m.args[2].value);
        }
        QMetaObject::invokeMethod(this, [this, typeKey, number, name]{
            if (!m_workspace) return;
            auto *list = activeOscList();
            if (!list) return;
            // Type-key factory — covers every cue subclass exposed in
            // the New-Cue menu. Returning nullptr means the controller
            // sent a typo or an unsupported type.
            std::unique_ptr<cues::Cue> cue;
            if      (typeKey == QLatin1String("memo"))       cue = std::make_unique<cues::MemoCue>();
            else if (typeKey == QLatin1String("osc"))        cue = std::make_unique<osc::OscCue>();
            else if (typeKey == QLatin1String("audio"))      cue = std::make_unique<audio::AudioCue>();
            else if (typeKey == QLatin1String("fade"))       cue = std::make_unique<cues::FadeCue>();
            else if (typeKey == QLatin1String("group"))      cue = std::make_unique<cues::GroupCue>();
            else if (typeKey == QLatin1String("wait"))       cue = std::make_unique<cues::WaitCue>();
            else if (typeKey == QLatin1String("light"))      cue = std::make_unique<lighting::LightCue>();
            else if (typeKey == QLatin1String("light-fade")) cue = std::make_unique<lighting::LightFadeCue>();
            else if (typeKey == QLatin1String("video"))      cue = std::make_unique<video::VideoCue>();
            else if (typeKey == QLatin1String("image"))      cue = std::make_unique<video::ImageCue>();
            else if (typeKey == QLatin1String("text"))       cue = std::make_unique<video::TextCue>();
            else if (typeKey == QLatin1String("midi"))       cue = std::make_unique<midi::MidiCue>();
            else if (typeKey == QLatin1String("msc"))        cue = std::make_unique<midi::MscCue>();
            else if (typeKey == QLatin1String("start"))      cue = std::make_unique<cues::StartCue>();
            else if (typeKey == QLatin1String("stop"))       cue = std::make_unique<cues::StopCue>();
            else if (typeKey == QLatin1String("goto"))       cue = std::make_unique<cues::GotoCue>();
            else if (typeKey == QLatin1String("pause"))      cue = std::make_unique<cues::PauseCue>();
            else if (typeKey == QLatin1String("load"))       cue = std::make_unique<cues::LoadCue>();
            else if (typeKey == QLatin1String("reset"))      cue = std::make_unique<cues::ResetCue>();
            else if (typeKey == QLatin1String("devamp"))     cue = std::make_unique<cues::DevampCue>();
            if (!cue) {
                statusBar()->showMessage(
                    tr("OSC cue/add: unknown type \"%1\"").arg(typeKey), 3000);
                return;
            }
            const int insertRow = list->cueCount();
            const double useNumber = (number > 0.0)
                ? number : double(insertRow + 1);
            cue->setField(QStringLiteral("number"), useNumber);
            cue->setField(QStringLiteral("name"),
                name.isEmpty() ? cue->typeName() : name);
            m_workspace->undoStack()->push(
                new core::InsertCueCommand(list, insertRow, std::move(cue)));
        }, Qt::QueuedConnection);
    });

    // Cue move — `/quewi/cue/<num>/move <new_row i>`. The number-in-
    // path route mirrors /quewi/cue/<n>/set/<field>: the OSC server's
    // pattern matcher handles the path-as-wildcard split. new_row is
    // 0-based and target-frame (after move): a cue at row 5 moved to
    // new_row=2 ends up at row 2; the existing rows 2..4 shift down.
    // Posts /quewi/notify/cue/moved and /quewi/notify/cueList/reordered
    // after the undo command applies, so remote caches stay in sync
    // without re-querying.
    // ADVANCE: out of a vamp / on from a hold / past a skip — the most urgent
    // one playing, or one cue's. (Not gated by the safe key: a remote is
    // deliberate, like /quewi/go.)
    sub("/quewi/advance", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{
            if (m_goEngine) m_goEngine->advance();
            updateAdvance();
        }, Qt::QueuedConnection);
    });
    sub("/quewi/cue/*/advance", [this](const osc::Message &m) {
        const auto parts = m.address.split(QChar('/'), Qt::SkipEmptyParts);
        bool ok = false;
        const double num = parts.value(2).toDouble(&ok);
        if (!ok) return;
        QMetaObject::invokeMethod(this, [this, num]{
            auto *list = activeOscList();
            if (!list || !m_goEngine) return;
            for (int r = 0; r < list->cueCount(); ++r)
                if (auto *c = list->cueAt(r); c && sameCueNumber(c->number(), num)) {
                    if (!m_goEngine->advanceCue(c))
                        statusBar()->showMessage(tr("Advance: cue %1 isn't in a vamp, hold or skip")
                                                     .arg(QString::number(num)), 3000);
                    updateAdvance();
                    return;
                }
        }, Qt::QueuedConnection);
    });
    sub("/quewi/cue/*/move", [this](const osc::Message &m) {
        const auto parts = m.address.split(QChar('/'), Qt::SkipEmptyParts);
        if (parts.size() < 4) return;
        bool ok = false;
        const double num = parts.value(2).toDouble(&ok);
        if (!ok) return;
        const auto rowOpt = osc::firstNumber(m);
        if (!rowOpt) return;
        const int newRow = static_cast<int>(*rowOpt);
        QMetaObject::invokeMethod(this, [this, num, newRow]{
            if (!m_workspace) return;
            auto *list = activeOscList();
            if (!list) return;
            for (int r = 0; r < list->cueCount(); ++r) {
                if (auto *c = list->cueAt(r); c && sameCueNumber(c->number(), num)) {
                    const int clamped = std::clamp(newRow, 0, list->cueCount());
                    if (clamped == r) return;
                    const QString cueId = c->id().toString();
                    m_workspace->undoStack()->push(
                        new core::MoveCueCommand(list, r, clamped));
                    pushOscNotify(
                        QStringLiteral("/quewi/notify/cue/moved"),
                        { osc::Argument::s(cueId),
                          osc::Argument::i(r),
                          osc::Argument::i(clamped) });
                    // Full ordered id list — lets a remote rebuild its
                    // cache without re-fetching every cue.
                    QJsonArray order;
                    for (int i = 0; i < list->cueCount(); ++i) {
                        if (auto *c2 = list->cueAt(i))
                            order.append(c2->id().toString());
                    }
                    pushOscNotify(
                        QStringLiteral("/quewi/notify/cueList/reordered"),
                        { osc::Argument::s(list->id().toString()),
                          osc::Argument::s(QString::fromUtf8(
                              QJsonDocument(order).toJson(
                                  QJsonDocument::Compact))) });
                    return;
                }
            }
        }, Qt::QueuedConnection);
    });

    // Workspace state — combined query used by remotes to show
    // 'unsaved changes' badges and the current show name.
    sub("/quewi/query/workspace",
        [this, replyToSender](const osc::Message &) {
        QJsonObject o;
        if (m_workspace) {
            o.insert(QStringLiteral("name"), m_workspace->name());
            o.insert(QStringLiteral("path"), m_currentPath);
            o.insert(QStringLiteral("dirty"), m_workspace->isDirty());
            // lastSavedTs: filesystem mtime of the current path,
            // 0 if untitled or save-never. Cheap enough at query
            // time that we don't need a cached value.
            qint64 lastSavedTs = 0;
            if (!m_currentPath.isEmpty()) {
                const QFileInfo fi(m_currentPath);
                if (fi.exists()) {
                    lastSavedTs = fi.lastModified().toSecsSinceEpoch();
                }
            }
            o.insert(QStringLiteral("lastSavedTs"), double(lastSavedTs));
        }
        replyToSender(QStringLiteral("/quewi/reply/workspace"),
            { osc::Argument::s(QString::fromUtf8(
                QJsonDocument(o).toJson(QJsonDocument::Compact))) });
    });

    // Richer cue-list reply — JSON array with cue counts and active
    // flag. Pairs with the legacy `/quewi/reply/cueLists s s s s ...`
    // form; remotes pick whichever shape they need.
    sub("/quewi/query/cueListDetails",
        [this, replyToSender](const osc::Message &) {
        QJsonArray arr;
        if (m_workspace) {
            const auto *active = m_workspace->activeCueList();
            for (const auto &up : m_workspace->cueLists()) {
                QJsonObject o;
                o.insert(QStringLiteral("id"), up->id().toString());
                o.insert(QStringLiteral("name"), up->name());
                o.insert(QStringLiteral("cueCount"), up->cueCount());
                o.insert(QStringLiteral("isActive"), up.get() == active);
                arr.append(o);
            }
        }
        replyToSender(QStringLiteral("/quewi/reply/cueListDetails"),
            { osc::Argument::s(QString::fromUtf8(
                QJsonDocument(arr).toJson(QJsonDocument::Compact))) });
    });

    // Cue remove by number. The recipient is the active cue list.
    sub("/quewi/cue/remove", [this](const osc::Message &m) {
        const auto numOpt = osc::firstNumber(m);
        if (!numOpt) return;
        const double num = *numOpt;
        QMetaObject::invokeMethod(this, [this, num]{
            if (!m_workspace) return;
            auto *list = activeOscList();
            if (!list) return;
            for (int r = 0; r < list->cueCount(); ++r) {
                if (auto *c = list->cueAt(r); c && sameCueNumber(c->number(), num)) {
                    m_workspace->undoStack()->push(
                        new core::RemoveCueCommand(list, r));
                    return;
                }
            }
        }, Qt::QueuedConnection);
    });

    // Workspace file ops. open/save take a no-args form; open with a
    // string arg loads from that path. These bypass the normal "save
    // dirty?" prompt — controllers are expected to coordinate that.
    sub("/quewi/workspace/new", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{ newShow(); },
                                  Qt::QueuedConnection);
    });
    sub("/quewi/workspace/open", [this](const osc::Message &m) {
        QString path;
        if (!m.args.empty() && m.args.front().tag == osc::Argument::Tag::String)
            path = std::get<QString>(m.args.front().value);
        QMetaObject::invokeMethod(this, [this, path]{
            if (path.isEmpty()) openShow();
            // Same unsaved-changes prompt as New / Open… — it used to load
            // straight over the current show and lose its edits.
            else if (maybeSaveChanges()) loadShowFromPath(path);
        }, Qt::QueuedConnection);
    });
    sub("/quewi/workspace/save", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{ saveShow(); },
                                  Qt::QueuedConnection);
    });
    // Relink missing files (Tools menu) from a remote: every cue whose file
    // isn't on this computer is pointed at the same-named file in `folder`
    // (and the folders inside it). No dialogs; one undo step; the reply
    // says what was found and what wasn't.
    sub("/quewi/workspace/relink", [this, replyToSender](const osc::Message &m) {
        if (m.args.empty() || m.args.front().tag != osc::Argument::Tag::String) return;
        const QString folder = std::get<QString>(m.args.front().value);
        QMetaObject::invokeMethod(this, [this, folder, replyToSender]{
            if (!m_workspace) return;
            const auto r = core::relinkMissingMedia(m_workspace.get(), folder);
            if (r.relinked > 0) prewarmAudioCues();
            statusBar()->showMessage(tr("Relink: %1 cue(s) relinked, %2 file(s) still missing")
                                         .arg(r.relinked).arg(r.stillMissing.size()), 6000);
            QJsonObject o;
            o.insert(QStringLiteral("relinked"), r.relinked);
            o.insert(QStringLiteral("stillMissing"), QJsonArray::fromStringList(r.stillMissing));
            o.insert(QStringLiteral("ambiguous"), QJsonArray::fromStringList(r.ambiguous));
            replyToSender(QStringLiteral("/quewi/reply/workspace/relink"),
                { osc::Argument::s(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))) });
        }, Qt::QueuedConnection);
    });

    // Undo / redo. The undo stack is workspace-owned, so the address
    // implicitly targets whatever workspace is currently loaded.
    sub("/quewi/undo", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{
            if (m_workspace) m_workspace->undoStack()->undo();
        }, Qt::QueuedConnection);
    });
    sub("/quewi/redo", [this](const osc::Message &) {
        QMetaObject::invokeMethod(this, [this]{
            if (m_workspace) m_workspace->undoStack()->redo();
        }, Qt::QueuedConnection);
    });

    // Generic field setter: /quewi/cue/<num>/set/<field> <value>
    // Subscribed via wildcard pattern; handler parses the address.
    sub("/quewi/cue/*/set/*", [this](const osc::Message &m) {
        // Address like "/quewi/cue/3.5/set/name"
        const auto parts = m.address.split(QChar('/'), Qt::SkipEmptyParts);
        if (parts.size() < 5) return;
        bool ok = false;
        const double num = parts.value(2).toDouble(&ok);
        if (!ok) return;
        const QString field = parts.value(4);
        if (m.args.empty()) return;
        QVariant v;
        const auto &a = m.args.front();
        switch (a.tag) {
        case osc::Argument::Tag::Int32:   v = std::get<qint32>(a.value); break;
        case osc::Argument::Tag::Int64:   v = static_cast<qlonglong>(std::get<qint64>(a.value)); break;
        case osc::Argument::Tag::Float32: v = std::get<float>(a.value); break;
        case osc::Argument::Tag::Double:  v = std::get<double>(a.value); break;
        case osc::Argument::Tag::String:  v = std::get<QString>(a.value); break;
        case osc::Argument::Tag::True:    v = true; break;
        case osc::Argument::Tag::False:   v = false; break;
        default: return;
        }
        QMetaObject::invokeMethod(this, [this, num, field, v]{
            if (!m_workspace) return;
            auto *list = activeOscList();
            if (!list) return;
            for (int r = 0; r < list->cueCount(); ++r) {
                if (auto *c = list->cueAt(r); c && sameCueNumber(c->number(), num)) {
                    // Through the undo stack like any Inspector edit: it's
                    // undoable, marks the show unsaved and reaches the crash
                    // journal. (A direct setField did none of that, so remote
                    // edits were silently lost on close.)
                    const QVariant old = c->field(field);
                    if (!old.isValid() || old == v) return;   // unknown field / no-op
                    m_workspace->undoStack()->push(
                        new core::EditCueFieldCommand(c, field, old, v));
                    // A new file decodes now, like the Inspector's Browse —
                    // otherwise the remote's first GO found it still decoding
                    // and played nothing.
                    if (field == QLatin1String("filePath"))
                        if (auto *snd = video::VideoCue::audioOf(c)) snd->prepare();
                    return;
                }
            }
        }, Qt::QueuedConnection);
    });

    // ============================================================
    // Remote API v4 — live mix, navigation, soundboard layers
    // ============================================================

    // Live control of a PLAYING audio cue's voice, addressed by cue number.
    // All three no-op safely when the cue isn't currently playing (no voice).
    //   /quewi/cue/<num>/level <dB  f>    — live output gain (e.g. -6.0)
    //   /quewi/cue/<num>/pan   <-1..1 f>  — live stereo pan (L -1 … +1 R)
    //   /quewi/cue/<num>/seek  <sec f>    — jump the playhead, in seconds
    // Implemented as one handler over the shared "/quewi/cue/*/<verb>" shape;
    // the trailing path segment selects the action.
    auto liveVoiceVerb = [this](const osc::Message &m) {
        const auto parts = m.address.split(QChar('/'), Qt::SkipEmptyParts);
        if (parts.size() < 4) return;                 // quewi cue <num> <verb>
        bool ok = false;
        const double num  = parts.value(2).toDouble(&ok);
        if (!ok) return;
        const QString verb = parts.value(3);
        const auto valOpt = osc::firstNumber(m);
        if (!valOpt) return;
        const double val = *valOpt;
        QMetaObject::invokeMethod(this, [this, num, verb, val]{
            if (!m_audioEngine) return;
            auto *list = activeOscList();
            if (!list) return;
            for (int r = 0; r < list->cueCount(); ++r) {
                auto *c = list->cueAt(r);
                if (!c || !sameCueNumber(c->number(), num)) continue;
                // A video cue rides its soundtrack; a seek moves the picture too.
                auto *vc = qobject_cast<video::VideoCue *>(c);
                if (verb == QLatin1String("seek") && vc && m_videoEngine && vc->currentVoiceId())
                    m_videoEngine->seek(vc->currentVoiceId(), qint64(std::max(0.0, val) * 1000.0));
                auto *ac = video::VideoCue::audioOf(c);
                const auto vid = ac ? ac->currentVoiceId() : 0;
                if (!vid) return;                     // not playing → no-op
                if      (verb == QLatin1String("level")) m_audioEngine->setVoiceGain(vid, val);
                else if (verb == QLatin1String("pan"))   m_audioEngine->setVoicePan(vid, std::clamp(val, -1.0, 1.0));
                else if (verb == QLatin1String("seek"))  m_audioEngine->seek(vid, val);
                return;
            }
        }, Qt::QueuedConnection);
    };
    sub("/quewi/cue/*/level", liveVoiceVerb);
    sub("/quewi/cue/*/pan",   liveVoiceVerb);
    sub("/quewi/cue/*/seek",  liveVoiceVerb);

    // Soundboard layer switch — /quewi/cart/layer <index i> (0-based).
    sub("/quewi/cart/layer", [this](const osc::Message &m) {
        const auto idx = osc::firstNumber(m);
        if (!idx) return;
        const int i = static_cast<int>(*idx);
        QMetaObject::invokeMethod(this, [this, i]{
            if (m_workspace && m_workspace->cart())
                m_workspace->cart()->setActiveLayer(i);
        }, Qt::QueuedConnection);
    });

    // Playhead navigation WITHOUT firing — move the cue-list selection so the
    // next /quewi/go targets a different cue. /quewi/reset returns to the top.
    auto moveSelection = [this](int delta, bool toTop) {
        QMetaObject::invokeMethod(this, [this, delta, toTop]{
            if (!m_model || !m_cueListView) return;
            const int rows = m_model->rowCount();
            if (rows <= 0) return;
            const int cur = m_cueListView->currentIndex().row();
            const int row = toTop ? 0
                          : std::clamp((cur < 0 ? 0 : cur) + delta, 0, rows - 1);
            m_cueListView->setCurrentIndex(m_model->index(row, 0));
        }, Qt::QueuedConnection);
    };
    sub("/quewi/select/next",     [moveSelection](const osc::Message &){ moveSelection(+1, false); });
    sub("/quewi/select/previous", [moveSelection](const osc::Message &){ moveSelection(-1, false); });
    sub("/quewi/reset",           [moveSelection](const osc::Message &){ moveSelection(0, true); });

    // ── Per-cue effect control: EQ / compressor / reverb / delay ────────
    // /quewi/cue/<num>/fx/<type>/<param> <value>
    //   type  ∈ eq | compressor | reverb | delay
    //   param ∈ the effect's parameter ids — eq: eqN_freq/eqN_gain/eqN_q/
    //           eqN_type/eqN_enabled (N=1..6); compressor: threshold/ratio/
    //           attack/release/knee/makeup; reverb: roomSize/damping/width/wet;
    //           delay: timeL/timeR/feedback/wet — or the special "enabled"
    //           (value != 0 => on) to bypass the whole effect.
    // Edits the STORED cue (so it persists and the next GO uses it) AND, when
    // the cue is currently playing, rides the live voice immediately. The
    // effect is created with default params if the cue didn't have one yet.
    // Unknown type/param are rejected (no silent no-op).
    sub("/quewi/cue/*/fx/*/*", [this](const osc::Message &m) {
        const auto parts = m.address.split(QChar('/'), Qt::SkipEmptyParts);
        if (parts.size() < 6) return;          // quewi cue <num> fx <type> <param>
        bool ok = false;
        const double num = parts.value(2).toDouble(&ok);
        if (!ok || m.args.empty()) return;
        const QString type  = parts.value(4);
        const QString param = parts.value(5);
        // Accept T/F (for "enabled") as well as any numeric tag.
        float val = 0.f;
        bool haveVal = false;
        const auto &a = m.args.front();
        if      (a.tag == osc::Argument::Tag::True)  { val = 1.f; haveVal = true; }
        else if (a.tag == osc::Argument::Tag::False) { val = 0.f; haveVal = true; }
        else if (const auto n = osc::toNumber(a))    { val = float(*n); haveVal = true; }
        if (!haveVal) return;
        QMetaObject::invokeMethod(this, [this, num, type, param, val]{
            auto *list = activeOscList();
            if (!list) return;
            for (int r = 0; r < list->cueCount(); ++r) {
                auto *c = list->cueAt(r);
                if (!c || !sameCueNumber(c->number(), num)) continue;
                // A video cue's effects are its soundtrack's.
                auto *vc = qobject_cast<video::VideoCue *>(c);
                auto *ac = vc ? vc->sound() : qobject_cast<audio::AudioCue *>(c);
                if (!ac) return;
                ac->setEffectParam(type, param, val);          // stored (next GO)
                m_workspace->markModified();   // not undoable, but it IS unsaved
                if (m_audioEngine)
                    if (const auto vid = ac->currentVoiceId())
                        m_audioEngine->setVoiceEffectParam(vid, type, param, val); // live
                return;
            }
        }, Qt::QueuedConnection);
    });

    // /quewi/cue/<num>/fx/list → reply /quewi/reply/cue/fx <json>
    //   JSON: { cue, effects:[ { type, name, enabled,
    //           params:[ { id, label, value, min, max } ] } ] }
    // Lets a remote discover each cue's effect chain + current values/ranges.
    sub("/quewi/cue/*/fx/list", [this, replyToSender](const osc::Message &m) {
        const auto parts = m.address.split(QChar('/'), Qt::SkipEmptyParts);
        if (parts.size() < 5) return;
        bool ok = false;
        const double num = parts.value(2).toDouble(&ok);
        if (!ok) return;
        auto *list = activeOscList();
        if (!list) return;
        for (int r = 0; r < list->cueCount(); ++r) {
            auto *c = list->cueAt(r);
            if (!c || !sameCueNumber(c->number(), num)) continue;
            auto *vc = qobject_cast<video::VideoCue *>(c);
            auto *ac = vc ? vc->sound() : qobject_cast<audio::AudioCue *>(c);
            if (!ac) return;
            replyToSender(QStringLiteral("/quewi/reply/cue/fx"),
                { osc::Argument::s(QString::fromUtf8(
                    QJsonDocument(ac->effectChainSummary())
                        .toJson(QJsonDocument::Compact))) });
            return;
        }
    });
}

core::CueList *MainWindow::activeOscList() const
{
    if (m_model && m_model->cueList()) return m_model->cueList();
    return m_workspace ? m_workspace->activeCueList() : nullptr;
}

void MainWindow::bindOscListener()
{
    if (!m_oscEngine) return;
    // The configured port (osc/udpPort, default 53535, documented in
    // docs/osc-control/reference.md) can fail to bind: another app holds it,
    // or — common on Windows — it's inside a reserved/excluded port range that
    // Hyper-V / WSL / Docker grabbed. Rather than run silently with NO OSC
    // (the old behaviour: a 3 s status flash and nothing else), try the
    // configured port, then a few stable fallbacks, and surface the actual
    // port — or a clear failure — loudly. listenUdp() closes any prior socket
    // first, so this is safe to call again to re-bind after a port change.
    QSettings oscSettings(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    // QUEWI_OSC_PORT: test copies (several on one computer) each get their own.
    const quint16 wantPort = qEnvironmentVariableIsSet("QUEWI_OSC_PORT")
        ? quint16(qEnvironmentVariableIntValue("QUEWI_OSC_PORT"))
        : quint16(oscSettings.value(QStringLiteral("osc/udpPort"), 53535).toUInt());
    const QList<quint16> candidates{ wantPort, 53000, 9000, 8010 };
    bool bound = false;
    for (quint16 p : candidates)
        if (m_oscEngine->listenUdp(p)) { bound = true; break; }

    if (bound) {
        const quint16 actual = m_oscEngine->udpPort();
        statusBar()->showMessage(
            tr("OSC remote listening on UDP %1").arg(actual), 4000);
        if (actual != wantPort) {
            ui::Notifications::instance().post(
                ui::Notifications::Level::Warn, QStringLiteral("OSC"),
                tr("Port %1 wasn't available (in use, or in a Windows-reserved "
                   "range) — OSC is listening on %2 instead. Point your "
                   "controller at port %2.").arg(wantPort).arg(actual));
        }
    } else {
        ui::Notifications::instance().post(
            ui::Notifications::Level::Error, QStringLiteral("OSC"),
            tr("Couldn't start the OSC remote listener — every port tried "
               "(%1, 53000, 9000, 8010) was unavailable. Remote control is off "
               "this session; free a port or change it in Preferences → OSC.")
                .arg(wantPort));
    }
}

void MainWindow::pushOscNotify(const QString &address,
                               std::vector<osc::Argument> args)
{
    if (m_oscSubscribers.empty()) return;
    osc::Message msg;
    msg.address = address;
    msg.args = std::move(args);
    for (const auto &s : m_oscSubscribers) {
        // A trailing "/*" means "this level and everything under it". Plain
        // OSC matching stops '*' at a '/', so the documented default
        // "/quewi/notify/*" used to match none of the two-level addresses
        // (/quewi/notify/cue/state, …) — subscribers got nothing.
        const bool deep = s.pattern.endsWith(QLatin1String("/*"))
            && osc::Pattern::matches(QString(s.pattern.chopped(1) + QStringLiteral("/*")), address);
        if (!deep && !osc::Pattern::matches(s.pattern, address)) continue;
        osc::Destination d;
        d.host = s.host;
        d.port = s.port;
        d.transport = osc::Destination::Udp;
        m_oscEngine->sendReply(d, msg);
    }
}

// ───────────────────────────────────────────────────────────────────
//  Playback push heartbeat — 4 Hz feed of /quewi/notify/cue/playback
//
//  The timer only ticks when there's both a subscriber AND something
//  to report. It self-stops as soon as one of those goes away. Stage
//  managers' remotes use the elapsed/remaining values to render a
//  transport progress bar — without this push the only way for a
//  remote to know playback position is to keep polling, which is
//  expensive and laggy.
// ───────────────────────────────────────────────────────────────────
void MainWindow::maybeStartPlaybackPush()
{
    if (!m_oscPlaybackTimer) {
        m_oscPlaybackTimer = new QTimer(this);
        m_oscPlaybackTimer->setInterval(250);   // 4 Hz
        connect(m_oscPlaybackTimer, &QTimer::timeout,
                this, &MainWindow::pushPlaybackHeartbeat);
    }
    if (m_oscPlaybackTimer->isActive()) return;
    if (m_oscSubscribers.empty()) return;
    if (!m_audioEngine || m_audioEngine->activeVoiceCount() <= 0) return;
    m_oscPlaybackTimer->start();
}

void MainWindow::pushPlaybackHeartbeat()
{
    // Bail out and stop the timer if nobody's listening or nothing
    // is playing. Saves CPU and battery when quewi is idle.
    if (m_oscSubscribers.empty()
        || !m_audioEngine
        || m_audioEngine->activeVoiceCount() <= 0)
    {
        if (m_oscPlaybackTimer) m_oscPlaybackTimer->stop();
        return;
    }

    auto *list = m_workspace ? m_workspace->activeCueList() : nullptr;
    const auto voices = m_audioEngine->activeVoices();
    for (const auto &v : voices) {
        // Resolve voice → owning cue. Cue is required to address
        // the push (`id` field); orphan voices skip silently.
        cues::Cue *owner = audioCueForVoice(list, v.id);
        if (!owner) continue;

        const bool paused = m_audioEngine->isPaused(v.id);
        const QString state = paused ? QStringLiteral("paused")
                                     : QStringLiteral("playing");
        const double elapsed = v.positionSeconds;
        const double remaining = (v.durationSeconds > 0.0)
            ? std::max(0.0, v.durationSeconds - v.positionSeconds)
            : -1.0;
        const double position = v.positionSeconds;

        pushOscNotify(QStringLiteral("/quewi/notify/cue/playback"),
            { osc::Argument::s(owner->id().toString()),
              osc::Argument::s(state),
              osc::Argument::d(elapsed),
              osc::Argument::d(remaining),
              osc::Argument::d(position) });
    }
}

void MainWindow::wireOscNotifications()
{
    // Disconnect anything we wired against the previous workspace —
    // resetWorkspace replaces the unique_ptr, so the old connections
    // are dead anyway, but clearing the list keeps the bookkeeping
    // honest and avoids accidental double-fires.
    for (auto &c : m_oscNotifyConnections) QObject::disconnect(c);
    m_oscNotifyConnections.clear();
    if (!m_workspace) return;

    wireOscListNotifications();

    // Workspace-level: active list switched.
    m_oscNotifyConnections.append(connect(m_workspace.get(),
        &core::Workspace::activeCueListChanged, this, [this] {
            // Follow the list remotes are now controlling — the row
            // notifications used to stay on the list active at load.
            wireOscListNotifications();
            if (auto *l = m_workspace->activeCueList()) {
                pushOscNotify(QStringLiteral("/quewi/notify/cueList/active"),
                    { osc::Argument::s(l->id().toString()),
                      osc::Argument::s(l->name()) });
            }
        }));
    wireOscWorkspaceNotifications();
}

void MainWindow::wireOscListNotifications()
{
    for (auto &c : m_oscListConnections) QObject::disconnect(c);
    m_oscListConnections.clear();
    auto *list = m_workspace ? m_workspace->activeCueList() : nullptr;
    if (!list) return;

    // List-level: rows added, removed, changed.
    m_oscListConnections.append(connect(list, &core::CueList::cueInserted, this,
        [this, list](int row) {
            if (auto *c = list->cueAt(row)) {
                // (cueId, row, cueNumber). The cue number went on
                // the end of the arg list (not in place of the row)
                // so older clients that only read the first two
                // args still parse correctly. The number lets
                // remotes immediately follow up with
                // /quewi/query/cue <num> to fetch the new cue's
                // full JSON, instead of having to re-query the
                // whole list to learn the number associated with
                // the row index.
                pushOscNotify(QStringLiteral("/quewi/notify/cue/added"),
                    { osc::Argument::s(c->id().toString()),
                      osc::Argument::i(row),
                      osc::Argument::d(c->number()) });
            }
        }));
    m_oscListConnections.append(connect(list, &core::CueList::cueChanged, this,
        [this, list](int row) {
            auto *c = list->cueAt(row);
            if (!c) return;
            pushOscNotify(QStringLiteral("/quewi/notify/cue/changed"),
                { osc::Argument::s(c->id().toString()),
                  osc::Argument::s(cueToJsonString(c)) });
        }));
    m_oscListConnections.append(connect(list, &core::CueList::aboutToRemoveCue, this,
        [this, list](int row) {
            if (auto *c = list->cueAt(row)) {
                pushOscNotify(QStringLiteral("/quewi/notify/cue/removed"),
                    { osc::Argument::s(c->id().toString()) });
            }
        }));
}

void MainWindow::wireOscWorkspaceNotifications()
{
    if (!m_workspace) return;

    // Workspace-level: dirty-state transitions. Remotes use this to
    // show 'unsaved changes' badges without polling. Pushed both
    // on becomes-dirty (any edit) and becomes-clean (save). The
    // existing /quewi/notify/workspace/changed remains for full
    // reloads — different semantic.
    m_oscNotifyConnections.append(connect(m_workspace.get(),
        &core::Workspace::dirtyChanged, this, [this] {
            pushOscNotify(QStringLiteral("/quewi/notify/workspace/dirty"),
                { (m_workspace && m_workspace->isDirty())
                    ? osc::Argument::T() : osc::Argument::F() });
        }));

    // GoEngine-level: cue actually fired (transport state push). The
    // controller side uses this to render a "now playing" view without
    // polling.
    if (m_goEngine) {
        m_oscNotifyConnections.append(connect(m_goEngine.get(),
            &GoEngine::cueFired, this, [this](cues::Cue *c) {
                if (!c) return;
                pushOscNotify(QStringLiteral("/quewi/notify/cue/state"),
                    { osc::Argument::s(c->id().toString()),
                      osc::Argument::s(QStringLiteral("fired")),
                      osc::Argument::d(c->number()) });
                // Kick the 4 Hz playback push so a remote subscriber
                // gets the first elapsed/remaining tick immediately,
                // instead of waiting up to 250 ms for the heartbeat
                // to wake on its own.
                maybeStartPlaybackPush();
            }));
    }
    // AudioEngine-level: voice finished playing (natural end or
    // explicit stop). Map the voice id back to the owning cue and
    // push a "finished" state.
    if (m_audioEngine) {
        m_oscNotifyConnections.append(connect(m_audioEngine.get(),
            &audio::AudioEngine::voiceFinished, this,
            [this](audio::VoiceId id) {
                if (!m_workspace) return;
                // A finished voice may belong to any cue list, not just
                // the active one, so search them all.
                for (const auto &up : m_workspace->cueLists()) {
                    if (auto *ac = audioCueForVoice(up.get(), id)) {
                        pushOscNotify(
                            QStringLiteral("/quewi/notify/cue/state"),
                            { osc::Argument::s(ac->id().toString()),
                              osc::Argument::s(QStringLiteral("finished")),
                              osc::Argument::d(ac->number()) });
                        return;
                    }
                }
            }));
    }
    // GoEngine-level: duration-based + instant cues. Audio + Video
    // are NOT routed through this path — their engines have real
    // per-voice finished signals. See AudioEngine block above for
    // audio; the VideoEngine block below covers video.
    if (m_goEngine) {
        m_oscNotifyConnections.append(connect(m_goEngine.get(),
            &GoEngine::cueFinished, this, [this](cues::Cue *c) {
                if (!c) return;
                pushOscNotify(QStringLiteral("/quewi/notify/cue/state"),
                    { osc::Argument::s(c->id().toString()),
                      osc::Argument::s(QStringLiteral("finished")),
                      osc::Argument::d(c->number()) });
            }));
    }
    // VideoEngine-level: a video voice finished (natural end or stop).
    // Clear the owning cue's live-voice handle (so the Inspector scrubber
    // stops targeting a dead layer) and push the OSC "finished" state,
    // mirroring the audio path above.
    if (m_videoEngine) {
        m_oscNotifyConnections.append(connect(m_videoEngine.get(),
            &video::VideoEngine::voiceFinished, this,
            [this](video::VideoVoiceId id) {
                if (!m_workspace || id == 0) return;
                for (const auto &up : m_workspace->cueLists()) {
                    auto *list = up.get();
                    if (!list) continue;
                    for (int r = 0; r < list->cueCount(); ++r) {
                        auto *vc = qobject_cast<video::VisualCue *>(list->cueAt(r));
                        if (vc && vc->currentVoiceId() == id) {
                            vc->setCurrentVoiceId(0);
                            pushOscNotify(
                                QStringLiteral("/quewi/notify/cue/state"),
                                { osc::Argument::s(vc->id().toString()),
                                  osc::Argument::s(QStringLiteral("finished")),
                                  osc::Argument::d(vc->number()) });
                            return;
                        }
                    }
                }
            }));
    }

    // One-shot: tell subscribers the workspace just changed (e.g.,
    // file loaded) so they can re-query.
    pushOscNotify(QStringLiteral("/quewi/notify/workspace/changed"), {});
}

void MainWindow::selectCueByNumber(double number)
{
    // The list the cue view shows — m_model's rows are what we index into.
    auto *list = m_model ? m_model->cueList() : nullptr;
    if (!list) return;
    for (int row = 0; row < list->cueCount(); ++row) {
        auto *c = list->cueAt(row);
        if (c && sameCueNumber(c->number(), number)) {
            m_cueListView->setCurrentIndex(m_model->index(row, 0));
            return;
        }
    }
}

void MainWindow::fireCueByNumber(double number)
{
    // Fire exactly that cue. This used to select-then-GO: an unknown number
    // left the selection alone and GO fired whatever was on standby, and a
    // disarmed cue made GO skip ahead to the next armed one. Like QLab's
    // /cue/x/start it also leaves the playhead where it is.
    auto *list = activeOscList();
    cues::Cue *cue = nullptr;
    for (int row = 0; list && row < list->cueCount(); ++row) {
        if (auto *c = list->cueAt(row); c && sameCueNumber(c->number(), number)) {
            cue = c;
            break;
        }
    }
    if (!cue) {
        statusBar()->showMessage(tr("OSC start: no cue %1").arg(number), 3000);
        return;
    }
    if (!cue->isArmed()) {
        statusBar()->showMessage(tr("OSC start: cue %1 is disarmed").arg(number), 3000);
        return;
    }
    if (collabBlocksLocalFire()) return;
    if (m_goEngine) m_goEngine->fire(cue);
}

void MainWindow::fireLinkedFor(cues::Cue *source)
{
    if (!source || !m_workspace) return;

    // If this fire is itself a link-fire we scheduled, consume the marker and
    // stop — that's what breaks the A→B→A bounce, and it works even when the
    // partner has a pre-wait so its cueFired arrives on a later event loop.
    if (m_pendingLinkFires.remove(source->id())) return;

    // Gather partners: the forward link this cue stores, plus any cue whose
    // link points back at this one (single-sided storage, bidirectional fire).
    const core::CueId fwd = source->linkedCueId();
    QList<cues::Cue *> targets;
    for (const auto &list : m_workspace->cueLists()) {
        for (int i = 0; i < list->cueCount(); ++i) {
            auto *c = list->cueAt(i);
            if (!c || c == source) continue;
            const bool isFwd = !fwd.isNull() && c->id() == fwd;
            const bool isRev = c->linkedCueId() == source->id();
            if ((isFwd || isRev) && !targets.contains(c)) targets.append(c);
        }
    }

    for (auto *t : targets) {
        // A marker must only exist for a fire that will really happen: a
        // leftover one would swallow the partner's NEXT genuine fire, so its
        // linked cue silently wouldn't follow (found by three auditors).
        if (!t->isArmed()) continue;   // GoEngine::fire would no-op
        if (collabGuestJoined()) continue;   // a guest's copy never fires
        // Mark before firing: the mix path emits mixCueFired() synchronously,
        // so the marker must already be in place when fireLinkedFor(t) re-enters.
        m_pendingLinkFires.insert(t->id());
        if (auto *mc = qobject_cast<mix::MixCue *>(t)) {
            // Returns false (and emits nothing) with no console connected.
            if (!m_mixView || !m_mixView->fireCueAtConsole(mc))
                m_pendingLinkFires.remove(t->id());
        } else if (m_goEngine) {
            m_goEngine->fire(t);
        } else {
            m_pendingLinkFires.remove(t->id());
        }
    }
}

} // namespace quewi
