#pragma once

#include "mix/ConsoleLink.h"

#include <QPointer>
#include <QSet>
#include <QWidget>
#include <memory>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QModelIndex;
class QSpinBox;
class QTableView;

namespace quewi::core { class CueList; class Workspace; }
namespace quewi::mix  { class MixCue; }

namespace quewi::ui {

class MixGridModel;

// The live-mixing page: a DCA cue grid plus the console connection.
//
// The workflow this implements, and the reason it's worth building: the
// software owns the bookkeeping — which mics are on which faders for this
// scene, everything else muted — and the human owns the mix. quewi Mix never
// recalls DCA fader levels. That restraint is the entire product.
class MixView : public QWidget {
    Q_OBJECT
public:
    explicit MixView(QWidget *parent = nullptr);
    ~MixView() override;

    void setWorkspace(core::Workspace *ws);
    void setCueList(core::CueList *list);

    // Fire the selected cue at the console, and advance. Returns false if
    // there's nothing to fire or no console.
    bool fireSelected();

    // Apply a specific mix cue to the console without advancing — the entry
    // point for cross-list links (a playback cue firing its paired DCA cue).
    // Sets it live, moves the grid marker onto it if it's in the shown list,
    // and emits mixCueFired(). Returns false with no console connected.
    bool fireCueAtConsole(quewi::mix::MixCue *cue);

    // Make this a secondary view (a detached mix window) that drives
    // `primary`'s console connection instead of opening its own.
    void setPrimary(MixView *primary);

    // Show Mode: GO stays live, programming is refused.
    void setShowModeLocked(bool locked);
    // Collaboration: a guest's console mustn't be driven from its copy of the
    // show (the host runs it). Non-empty = refuse every fire with this text.
    void setFireBlocked(const QString &why) { m_fireBlocked = why; }

    // ── State for the main transport bar's DCA GO button ──────────────
    // MixView owns the mix list + console link, so it answers whether a DCA
    // GO is possible and what the next cue is. The transport bar only shows
    // the result — it stays free of mix types. mixStateChanged() fires
    // whenever any of these answers could have changed.
    bool    canFireNext() const;   // console connected AND a cue is queued
    QString dcaGoTooltip() const;  // describes the next cue, or why disabled

    // The console this view fires at: its own, or the main view's when
    // detached. Null when nothing's been connected. Public so other windows
    // (the Show Recorder's "Names from desk") can READ from the desk;
    // mixStateChanged() fires whenever it, or its state, changes.
    mix::ConsoleLink *activeLink() const;

    // Add a mix cue after the selection (or at the end), and start editing it.
    void addCue();
    // Delete the selected cue.
    void deleteSelectedCue();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void statusMessage(const QString &text);
    // Emitted when the DCA GO's availability or next-cue label could have
    // changed: selection moved, a console connected/dropped, or the mix list
    // was swapped. The main window refreshes the transport bar's DCA GO on it.
    void mixStateChanged();
    // Emitted whenever this view fires a mix cue at the console (via GO, the
    // transport DCA GO, or a cross-list link). The main window uses it to fire
    // the cue's linked playback partner.
    void mixCueFired(quewi::mix::MixCue *cue);

private slots:
    void onAddCue()    { addCue(); }
    void onDeleteCue() { deleteSelectedCue(); }
    void onEditChannels();
    void onImportTmix();
    void onConnectClicked();
    void onLinkState(quewi::mix::ConsoleLink::State state);
    void onResyncRequired(const QString &reason);
    void onCueEdited(quewi::mix::MixCue *cue);
    // Double-clicking a DCA cell opens the "who's on this DCA?" picker.
    void onCellDoubleClicked(const QModelIndex &index);
    void onStripReassigned(int fromStrip, int toStrip);
    void onEnsembleRenamed(const QString &from, const QString &to);
    void repushLiveCue();

private:
    void buildUi();
    void refreshConnectionUi();
    // Sets both our pointer and the grid's live-row marker, so the row painted
    // "on the desk" is always the cue we're actually pushing.
    void setLiveCue(mix::MixCue *cue);
    void checkSceneSafe();
    mix::MixCue *selectedCue() const;

    // consoleOwner() is the view that owns the console link (and its live cue).
    MixView          *consoleOwner();
    bool              consoleConnected() const;
    // The show's registered channels — the only ones a cue may mute.
    QSet<int>         controlledStrips() const;
    void              applyToConsole(mix::MixCue *cue);
    bool              fireCue(mix::MixCue *cue, bool fromLink);

    QPointer<core::Workspace> m_workspace;

    QTableView   *m_table   = nullptr;
    MixGridModel *m_model   = nullptr;

    QComboBox   *m_protocol = nullptr;
    QLineEdit   *m_host     = nullptr;
    QPushButton *m_connect  = nullptr;
    QLabel      *m_status   = nullptr;
    QLabel      *m_warning  = nullptr;   // the Scene Safe / registration banner
    QSpinBox    *m_dcaCount = nullptr;
    QPushButton *m_go       = nullptr;
    QPushButton *m_addBtn      = nullptr;
    QPushButton *m_delBtn      = nullptr;
    QPushButton *m_importBtn   = nullptr;
    QPushButton *m_channelsBtn = nullptr;
    bool         m_showLocked  = false;
    QString      m_fireBlocked;

    std::unique_ptr<mix::ConsoleLink> m_link;

    // The cue currently applied to the console. Editing THIS cue live-updates
    // the desk; editing any other one only edits the show.
    QPointer<QObject> m_liveCue;

    // Set on a detached view: the main view whose console we drive.
    QPointer<MixView> m_primary;

    // Selection carried across a model reset (see buildUi).
    QPointer<QObject> m_resetSelCue;
    int               m_resetSelCol = -1;
};

} // namespace quewi::ui
