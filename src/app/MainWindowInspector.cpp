// The Inspector's two designs: View → Inspector Design → Classic / New.
//
// Classic is the original and the default; New is the redesign
// (ui/InspectorNewDesign.cpp). The choice is kept in QSettings
// ("ui/inspectorDesign"). The design is fixed when an Inspector is made, so
// switching makes a fresh one, hands it everything the old one had and puts it
// in the same dock at the same width, on the same cue.

#include "MainWindow.h"

#include "audio/AudioCue.h"
#include "audio/AudioEngine.h"
#include "core/Workspace.h"
#include "cues/Cue.h"
#include "midi/MidiEngine.h"
#include "ui/AudioEditorWindow.h"
#include "ui/CueListView.h"
#include "ui/Inspector.h"
#include "ui/VideoEditorWindow.h"
#include "video/VideoCue.h"
#include "video/VideoEngine.h"

#include <QAction>
#include <QActionGroup>
#include <QDockWidget>
#include <QMenu>
#include <QSettings>

using namespace quewi;

QString MainWindow::savedInspectorDesign()
{
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    return s.value(QStringLiteral("ui/inspectorDesign")).toString() == QLatin1String("new")
               ? QStringLiteral("new") : QStringLiteral("classic");
}

QString MainWindow::inspectorDesign() const
{
    return m_inspector && m_inspector->design() == ui::Inspector::Design::New
               ? QStringLiteral("new") : QStringLiteral("classic");
}

// What the Inspector asks the window to do. Run for every Inspector made.
void MainWindow::wireInspector()
{
    // Video cue soundtrack: "Edit sound…" and video ↔ audio conversion.
    connect(m_inspector, &ui::Inspector::editSoundRequested,
            this, [this](audio::AudioCue *sound) { openAudioEditor(sound); });
    connect(m_inspector, &ui::Inspector::editVideoRequested,
            this, [this](video::VideoCue *vc) { openVideoEditor(vc); });
    connect(m_inspector, &ui::Inspector::editLightTriggersRequested, this,
            [this](audio::AudioCue *sound) {
                if (auto *editor = openAudioEditor(sound)) editor->showLightingTab();
            });
    connect(m_inspector, &ui::Inspector::convertCueRequested,
            this, &MainWindow::convertCue, Qt::QueuedConnection);   // off the Inspector's stack
    // Plays on (shared shows): the same machines and undo step as right-click → Plays on.
    m_inspector->setPlaysOnProvider([this] { return playsOnMachines(); });
    connect(m_inspector, &ui::Inspector::playsOnChosen, this,
            [this](cues::Cue *cue, const QString &value, const QString &name) {
                applyPlaysOn({ cue }, value, name);
            });
}

void MainWindow::setupInspectorDesignMenu(QMenu *viewMenu)
{
    auto *menu = viewMenu->addMenu(tr("Inspector &Design"));
    auto *group = new QActionGroup(menu);
    m_actInspectorClassic = menu->addAction(tr("&Classic"));
    m_actInspectorNew = menu->addAction(tr("&New"));
    for (QAction *a : { m_actInspectorClassic, m_actInspectorNew }) {
        a->setCheckable(true);
        group->addAction(a);
    }
    const bool isNew = inspectorDesign() == QLatin1String("new");
    m_actInspectorNew->setChecked(isNew);
    m_actInspectorClassic->setChecked(!isNew);
    connect(m_actInspectorClassic, &QAction::triggered, this,
            [this] { setInspectorDesign(QStringLiteral("classic"), true); });
    connect(m_actInspectorNew, &QAction::triggered, this,
            [this] { setInspectorDesign(QStringLiteral("new"), true); });
}

void MainWindow::setInspectorDesign(const QString &design, bool remember)
{
    const bool wantNew = design == QLatin1String("new");
    if (remember) {
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        s.setValue(QStringLiteral("ui/inspectorDesign"), wantNew ? QStringLiteral("new")
                                                                : QStringLiteral("classic"));
    }
    if (m_actInspectorNew) m_actInspectorNew->setChecked(wantNew);
    if (m_actInspectorClassic) m_actInspectorClassic->setChecked(!wantNew);
    if (!m_inspectorDock || !m_inspector || (inspectorDesign() == QLatin1String("new")) == wantNew)
        return;

    ui::Inspector *old = m_inspector;
    const bool enabled = old->isEnabled();
    const bool docked = !m_inspectorDock->isFloating() && m_inspectorDock->isVisible();
    const int width = m_inspectorDock->width();
    old->dockAllSections();   // torn-off sections come home before it goes
    old->setCue(nullptr);

    m_inspector = new ui::Inspector(this, wantNew ? ui::Inspector::Design::New
                                                  : ui::Inspector::Design::Classic);
    wireInspector();
    m_inspector->setWorkspace(m_workspace.get());
    m_inspector->setAudioEngine(m_audioEngine.get());
    m_inspector->setVideoEngine(m_videoEngine.get());
    m_inspector->setMidiEngine(m_midiEngine.get());
    m_inspector->setEnabled(enabled);
    m_inspectorDock->setWidget(m_inspector);
    old->hide();
    old->deleteLater();
    m_inspector->setCue(m_cueListView ? m_cueListView->currentCue() : nullptr);
    // The panel keeps the width it had.
    if (docked) resizeDocks({ m_inspectorDock }, { width }, Qt::Horizontal);
}
