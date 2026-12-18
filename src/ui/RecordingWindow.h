#pragma once

#include "ui/RecordingWidgets.h"        // first: it brings QUndoStack in before the session header

#include <QPointer>
#include <QVector>
#include <QWidget>

#include <memory>

class QFrame;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QScrollBar;
class QSlider;
class QSplitter;
class QTimer;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;

namespace quewi::ui {

// "Recording" — one take of the Show Recorder, opened (docs/dev/show-recorder.md,
// "Phase 2"). The take is ONE file with every stem in it; here each stem gets
// its own lane to see and hear on its own, to level, mute and solo, to open in
// the audio editor, and to export back out as separate files, a stereo mix or
// one multitrack file. Nothing done here changes the recorded audio.
//
// The window works a record::RecordingSession it is given (and doesn't own).
// It never builds an audio editor or a cue itself: it asks the app to, through
// editStemRequested and makeCueRequested.
//
// Keys: Space play / stop · Home back to the start · , and . previous / next
// marker · L loop the selection · F follow the playhead · Up / Down move between
// stems · M mute · S solo · Enter open the stem in the audio editor · Esc clear
// the selection · Ctrl+wheel zoom · Ctrl+0 whole show · Ctrl+E export ·
// Ctrl+S save · Ctrl+Z / Ctrl+Shift+Z undo / redo.
class RecordingWindow : public QWidget {
    Q_OBJECT
public:
    explicit RecordingWindow(record::RecordingSession *session, QWidget *parent = nullptr);
    ~RecordingWindow() override;

    record::RecordingSession *session() const { return m_session; }

    // Lane height, zoom, the splitter and the window size are remembered under
    // "recordingWindow/". Off = never read or written (tests, previews). A file
    // path = keep them in that ini file instead of the app's settings (tests).
    // Call before the window is first shown.
    void setRemembersState(bool on) { m_remember = on; }
    void setSettingsFile(const QString &iniPath) { m_settingsFile = iniPath; }

    // ── What's on screen ───────────────────────────────────────────────
    RecordingTimeline *timeline() const { return m_timeline; }
    // The lanes in the order shown (hidden stems have none), and one stem's lane.
    QVector<StemLane *> lanes() const { return m_lanes; }
    StemLane *laneFor(int stem) const;
    const QVector<TimelineMarker> &markers() const { return m_markers; }

    // The stem the keyboard and "Edit stem…" act on (-1 = none).
    int currentStem() const { return m_current; }
    int laneHeight() const { return m_laneHeight; }
    bool followsPlayhead() const { return m_follow; }
    bool loopsSelection() const { return m_loop; }

    bool hasSelection() const { return m_timeline->hasSelection(); }
    qint64 selectionFrom() const { return m_timeline->selectionFrom(); }
    qint64 selectionTo() const { return m_timeline->selectionTo(); }

    // The export dialog (made the first time it's needed), and what Export
    // would ask the session for right now.
    RecordingExportDialog *exportDialog();
    record::ExportRequest exportRequest();

public slots:
    // Read the session again from scratch (after it opened another take).
    void refresh();

    // ── Transport ──────────────────────────────────────────────────────
    void play();
    void stop();
    void togglePlay();
    void returnToStart();
    void previousMarker();
    void nextMarker();
    void jumpTo(qint64 sample);
    void jumpToMarker(int index);               // an index into markers()
    void setLoopSelection(bool on);
    void setFollowsPlayhead(bool on);

    // ── View ───────────────────────────────────────────────────────────
    void setSelection(qint64 from, qint64 to);
    void clearSelection();
    void zoomIn();
    void zoomOut();
    void zoomToFit();
    void zoomToSelection();
    void setLaneHeight(int height);
    void setCurrentStem(int stem);

    // ── Stems ──────────────────────────────────────────────────────────
    // Open a stem in the audio editor (-1 = the current stem): the selected
    // range if there is one, otherwise the whole take. Emits editStemRequested
    // when the session has the stem ready.
    void editStem(int stem = -1);
    void revertStemEdits(int stem);
    void setStemHidden(int stem, bool hidden);
    void showAllStems();
    void setStemColor(int stem, const QColor &color);       // invalid = automatic
    void soloOnly(int stem);

    // ── Out ────────────────────────────────────────────────────────────
    void showExport(quewi::record::ExportRequest::Kind kind = quewi::record::ExportRequest::Kind::Stems,
                    bool onlySelection = false);
    void makeCueFromSelection();
    bool save();

signals:
    // The stem is extracted and ready: the app opens the audio editor on this
    // model, and calls session()->commitStemEdits(stem, *model) when it closes.
    void editStemRequested(int stem, std::shared_ptr<quewi::audio::AudioEditorModel> model);
    // "Make a cue from selection": the app picks the file and the cue list, then
    // calls session()->startMakeCueFile(from, to, path).
    void makeCueRequested(qint64 from, qint64 to);

protected:
    void showEvent(QShowEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    enum class Notice { None, Info, Good, Warn, Error };

    QWidget *buildHeader();
    QWidget *buildTransport();
    QWidget *buildNotice();
    QWidget *buildTimeline();
    QWidget *buildMarkerPanel();
    QWidget *buildSelectionBar();

    void rebuildLanes();
    void syncLanes();
    void rebuildMarkers();
    void filterMarkers();
    void updateHeader();
    void updateDirty();
    void updateReadout();
    void updateTransport();
    void updateSelectionBar();
    void updateScrollBar();
    void updateStemSummary();
    void applyLoop();
    void stemEdited(int index, const record::StemMix &stem);
    void showStemMenu(int stem, const QPoint &globalPos, StemLane::Menu menu);
    void showHiddenMenu();
    void moveCurrent(int by);
    void showNotice(Notice kind, const QString &text, const QString &revealPath = {}, double progress = -1.0);
    void restoreState();
    void saveState();

    record::RecordingSession *m_session = nullptr;
    RecordingTimeline *m_timeline = nullptr;
    QVector<TimelineMarker> m_markers;
    QVector<StemLane *> m_lanes;
    QPointer<RecordingExportDialog> m_export;

    int  m_current = -1;
    int  m_laneHeight = 48;
    bool m_follow = true;
    bool m_loop = false;
    bool m_editBusy = false;
    bool m_gesture = false;         // a fader is being dragged
    bool m_macroOpen = false;       // …and its changes are being gathered into one undo step
    bool m_rebuilding = false;      // lanes are being swapped: focus moving about means nothing
    bool m_remember = true;
    bool m_restored = false;
    QString m_settingsFile;
    QString m_revealPath;

    // Header
    QLabel      *m_name = nullptr;
    QLabel      *m_sub = nullptr;
    QLabel      *m_length = nullptr;
    QLabel      *m_startsAt = nullptr;
    QLabel      *m_format = nullptr;
    QLabel      *m_stemTotal = nullptr;
    QLabel      *m_dirtyDot = nullptr;
    QLabel      *m_dirtyText = nullptr;
    QPushButton *m_save = nullptr;
    QPushButton *m_exportButton = nullptr;

    // Transport
    QToolButton *m_toStart = nullptr;
    QToolButton *m_prev = nullptr;
    QToolButton *m_play = nullptr;
    QToolButton *m_next = nullptr;
    QToolButton *m_loopButton = nullptr;
    QLabel      *m_tc = nullptr;
    QLabel      *m_since = nullptr;
    QToolButton *m_followButton = nullptr;
    QToolButton *m_zoomOut = nullptr;
    QToolButton *m_zoomIn = nullptr;
    QToolButton *m_zoomFit = nullptr;

    // Notice
    QFrame       *m_notice = nullptr;
    QLabel       *m_noticeText = nullptr;
    QProgressBar *m_noticeProgress = nullptr;
    QPushButton  *m_noticeReveal = nullptr;

    // Timeline
    QLabel        *m_stemSummary = nullptr;
    QPushButton   *m_hiddenButton = nullptr;
    QSlider       *m_heightSlider = nullptr;
    TimelineRuler *m_ruler = nullptr;
    QScrollArea   *m_laneScroll = nullptr;
    QWidget       *m_laneHost = nullptr;
    QVBoxLayout   *m_laneLayout = nullptr;
    QLabel        *m_empty = nullptr;
    QScrollBar    *m_hscroll = nullptr;
    QSplitter     *m_splitter = nullptr;

    // Markers
    QLabel      *m_markerCount = nullptr;
    QLineEdit   *m_markerSearch = nullptr;
    QTreeWidget *m_markerList = nullptr;
    QLabel      *m_markersEmpty = nullptr;

    // Selection bar
    QLabel      *m_selectionText = nullptr;
    QPushButton *m_zoomSelection = nullptr;
    QPushButton *m_clearSelection = nullptr;
    QPushButton *m_exportSelection = nullptr;
    QPushButton *m_makeCue = nullptr;
    QPushButton *m_editButton = nullptr;

    QTimer *m_meterTimer = nullptr;
};

} // namespace quewi::ui
