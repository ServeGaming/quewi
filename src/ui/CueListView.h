#pragma once

#include <QList>
#include <QPointer>
#include <QTreeView>
#include <QUrl>

#include <functional>

#include "ui/PlaysOnPicker.h"

class QContextMenuEvent;

namespace quewi::core { class CueListModel; class Workspace; }
namespace quewi::cues { class Cue; }

namespace quewi::ui {

// Wraps a QTreeView with quewi-specific defaults: virtualized rows,
// configurable columns, single-click selection, no expansion arrows
// (groups land in Phase 6 — until then the model is flat).
class CueListView : public QTreeView {
    Q_OBJECT
public:
    explicit CueListView(QWidget *parent = nullptr);
    ~CueListView() override;

    void setWorkspace(core::Workspace *workspace);
    void setModel(QAbstractItemModel *model) override;

    // Hide rows whose name/type/number don't contain `substring`.
    // Empty substring shows everything. Case-insensitive.
    void setFilterText(const QString &substring);
    QString filterText() const { return m_filterText; }

    cues::Cue *currentCue() const;
    cues::Cue *nextCue() const;

    // After GO on the last cue the playhead goes "past the end": nothing is
    // on standby, so the next GO does nothing (QLab semantics). Without this
    // the playhead stayed on the last cue and a second GO fired it again. Any
    // real selection (click, arrow key, Goto) clears it.
    void setPlayheadPastEnd();
    bool isPlayheadPastEnd() const { return m_pastEnd; }

    // Clipboard helpers exposed for the empty-area context menu (the menu
    // itself is built by MainWindow, which owns the cue-creation actions).
    bool canPasteCues() const;
    void pasteCuesAtEnd();

    // Re-reads QSettings ui/cueColumns/* and updates which optional columns
    // are visible. Called after Preferences saves.
    void applyColumnVisibility();

    // Show Mode — when true, the list still accepts selection and Space
    // (GO) but rejects edits: external file drops, internal row drag-
    // reorder, cut / paste / duplicate keyboard shortcuts, and the
    // context-menu Insert/Delete actions. MainWindow toggles this when
    // entering / leaving Show Mode.
    void setShowModeLocked(bool locked);
    bool showModeLocked() const { return m_showLocked; }

    // Shared shows (Part 3): the machines the right-click "Plays on ▸" menu
    // offers besides Default and This computer (the host). No provider = no
    // menu. Choosing applies to every selected cue, one undo step.
    using PlaysOnProvider = std::function<QList<PlaysOnPicker::Machine>()>;
    void setPlaysOnProvider(PlaysOnProvider fn) { m_playsOnProvider = std::move(fn); }

signals:
    void currentCueChanged(quewi::cues::Cue *cue);
    void goRequested();
    void cueDoubleClicked(quewi::cues::Cue *cue);
    // External drop with file URLs onto the list — MainWindow turns these
    // into the appropriate cue type at the requested row.
    void filesDropped(const QList<QUrl> &urls, int insertRow);
    // Insert above / below from the context menu — MainWindow opens its
    // own insert flow at the requested row (typically the new-cue picker).
    void insertRequested(int row);
    // Right-click on empty space (no cue under the cursor). MainWindow pops
    // a menu to create a new cue, paste, import from URL, or open preferences.
    void emptyAreaContextMenuRequested(const QPoint &globalPos);
    void zoomChanged(double zoom);

public:
    // Zoom: the list's text (and so its rows) at 70–300 %, for anyone who
    // needs it bigger. Ctrl+wheel, Ctrl+= / Ctrl+- / Ctrl+0 over the list,
    // or a trackpad pinch (macOS).
    // Remembered on this computer (QSettings "cueList/zoom").
    double zoom() const { return m_zoom; }
    void   setZoom(double z);
    static constexpr double kMinZoom = 0.7, kMaxZoom = 3.0, kZoomStep = 0.1;

protected:
    void wheelEvent(QWheelEvent *event) override;
    bool viewportEvent(QEvent *event) override;   // trackpad pinch = zoom
    void keyPressEvent(QKeyEvent *event) override;
    void currentChanged(const QModelIndex &current, const QModelIndex &previous) override;
    void dropEvent(QDropEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;

private:
    void applyZoom();
    void scaleColumns(double factor);
    double m_zoom = 1.0;
    int    m_zoomWheel = 0;            // part-notches from a high-res wheel
    double m_zoomPinch = 0.0;          // part-steps of a trackpad pinch
    void copyCuesToClipboard(const QList<cues::Cue *> &cues) const;
    void cutCuesToClipboard(const QList<cues::Cue *> &cues, int currentRow);
    void pasteCuesFromClipboard(int afterRow);
    void duplicateCues(const QList<cues::Cue *> &cues, int afterRow);
    bool clipboardHasCues() const;
    void applyFilter();
    bool rowMatchesFilter(int row) const;

    QPointer<core::Workspace> m_workspace;
    QString m_filterText;
    PlaysOnProvider m_playsOnProvider;

    // Drag-indicator state — tracked so paintEvent can draw a thicker
    // line than the default 1px QStyle drop indicator. Cleared on drop
    // or dragLeave.
    bool      m_dragActive = false;
    QModelIndex m_dragIndex;
    int       m_dragPos = 0;   // QAbstractItemView::DropIndicatorPosition

    // Show Mode lock — see setShowModeLocked.
    bool      m_showLocked = false;
    bool      m_pastEnd = false;   // see setPlayheadPastEnd
    QAbstractItemView::EditTriggers m_savedEditTriggers{};
};

} // namespace quewi::ui
