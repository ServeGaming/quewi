#pragma once

// The pieces of the Recording window (ui::RecordingWindow, Show Recorder
// phase 2): the timeline (what part of the take is on screen, the selection,
// the playhead), its ruler with the marker flags, one lane per stem, and the
// export dialog. See docs/dev/show-recorder.md, "Phase 2".

// QUndoStack first: the session header names it as `class QUndoStack *` inside
// its namespace, which declares a new quewi::record::QUndoStack unless the
// real one has already been seen.
#include <QUndoStack>

#include "record/RecordingSession.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QDialog>
#include <QObject>
#include <QPainter>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

class QButtonGroup;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QRadioButton;

namespace quewi::ui {

// The strip on the left of every lane (name, M, S, level, meter). The ruler
// starts where it ends, so times line up down the whole window.
constexpr int kLaneHeaderWidth = 296;
constexpr int kLaneHeightMin = 22;
constexpr int kLaneHeightMax = 120;
// At this height and above a lane has a second row (a longer level fader, pan).
constexpr int kLaneTwoRowHeight = 44;

// The colour a stem gets when it hasn't been given one.
QColor autoStemColor(int index);
QColor stemColor(const record::StemMix &s, int index);
// The colours offered in a stem's colour menu.
QVector<QColor> stemPalette();

QString gainText(double db);        // "0 dB", "−3.5 dB", "+2 dB", "off"
QString panText(double pan);        // "centre", "left 40", "right 100"
QString spanText(double seconds);   // "4 min 12 s", "12.4 s", "1 h 02 min"
QString clockText(double seconds);  // "1:02:04", "2:04"

// Level fader travel 0..1 ↔ dB. 0 = off; the rest is -60 … +12 dB.
double gainFromPosition(double position);
double positionFromGain(double db);

// A marker as the window shows it: the take's markers and its dropouts.
struct TimelineMarker {
    enum class Tone { Go, Manual, Alert, Fault };
    qint64  sample = 0;
    qint64  length = 0;         // dropouts: how many samples were lost
    QString label;              // "Q 23 · Defying Gravity", "Mic 7 crackle", "Dropout — 0.4 s lost"
    QString kind;               // the marker's kind, or "dropout"
    QString timecode;
    Tone    tone = Tone::Manual;
};
QColor markerColor(TimelineMarker::Tone tone);

// What part of the take is on screen, what's selected, where the playhead is.
// One of these is shared by the ruler and every lane.
class RecordingTimeline : public QObject {
    Q_OBJECT
public:
    explicit RecordingTimeline(QObject *parent = nullptr);

    void setTake(qint64 frames, int sampleRate);
    qint64 frames() const { return m_frames; }
    int sampleRate() const { return m_sampleRate; }

    // The width, in pixels, of the part of a lane that shows the waveform.
    void setViewWidth(int px);
    int viewWidth() const { return m_width; }

    double samplesPerPixel() const { return m_spp; }
    qint64 viewStart() const { return m_start; }
    qint64 viewEnd() const;
    double xForSample(qint64 sample) const;
    qint64 sampleForX(double x) const;

    double fitSamplesPerPixel() const;      // the whole take across the width
    double minSamplesPerPixel() const;      // as close in as it goes
    bool isFitted() const { return m_fit; } // showing the whole take (and stays so on resize)

    void setView(qint64 start, double samplesPerPixel);
    void setViewStart(qint64 start);
    void zoomBy(double factor, double anchorX);     // factor > 1 = closer in
    void fit();
    void zoomToRange(qint64 from, qint64 to);
    void reveal(qint64 sample);                     // scroll so this sample is on screen

    bool hasSelection() const { return m_selTo > m_selFrom; }
    qint64 selectionFrom() const { return m_selFrom; }
    qint64 selectionTo() const { return m_selTo; }
    void setSelection(qint64 a, qint64 b);          // either order; equal = none
    void clearSelection();

    qint64 playhead() const { return m_playhead; }
    void setPlayhead(qint64 sample);

signals:
    void viewChanged();
    void selectionChanged();
    void playheadChanged(qint64 before, qint64 now);

private:
    void clampView();

    qint64 m_frames = 0;
    int    m_sampleRate = 48000;
    int    m_width = 0;
    double m_spp = 1.0;
    qint64 m_start = 0;
    bool   m_fit = true;
    qint64 m_selFrom = 0, m_selTo = 0;
    qint64 m_playhead = 0;
};

// The time ruler over the lanes: timecode and time-from-the-start at round
// values, a flag for every marker, the selection and the playhead. Click a
// flag to jump to it, click elsewhere to move the playhead, drag to select.
class TimelineRuler : public QWidget {
    Q_OBJECT
public:
    explicit TimelineRuler(RecordingTimeline *timeline, QWidget *parent = nullptr);

    void setMarkers(const QVector<TimelineMarker> &markers);
    // Sample → "hh:mm:ss:ff", and the time of day (seconds since midnight) of
    // the first sample, so the ticks land on round timecodes.
    void setTimecode(std::function<QString(qint64)> timecodeAt, double startSecondsOfDay);

    // Which marker's flag is at this point (-1 = none), and where a marker's
    // flag is — for the mouse, and for tests.
    int markerAt(const QPoint &pos) const;
    QPoint flagPoint(int marker) const;

    QSize sizeHint() const override;

signals:
    void seekRequested(qint64 sample);
    void markerClicked(int index);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    bool event(QEvent *event) override;

private:
    RecordingTimeline *m_timeline;
    QVector<TimelineMarker> m_markers;
    std::function<QString(qint64)> m_timecodeAt;
    double m_startOfDay = 0.0;
    bool   m_pressed = false;
    bool   m_dragging = false;
    int    m_pressX = 0;
    qint64 m_pressSample = 0;
};

// A small horizontal fader for a lane: level, or pan (centre detent). It
// moves by how far you drag, never jumps to where you click, and ignores the
// mouse wheel, so scrolling the lanes can't change a mix. Double-click puts
// it back to its resting value.
class LaneSlider : public QWidget {
    Q_OBJECT
public:
    enum class Kind { Level, Pan };
    explicit LaneSlider(Kind kind, QWidget *parent = nullptr);

    double position() const { return m_pos; }       // 0..1
    void setPosition(double position);              // no signal
    void setRestingPosition(double position) { m_rest = position; }
    bool isHeld() const { return m_held; }

signals:
    void grabbed();
    void moved(double position);
    void released();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void focusInEvent(QFocusEvent *event) override { QWidget::focusInEvent(event); update(); }
    void focusOutEvent(QFocusEvent *event) override { QWidget::focusOutEvent(event); update(); }

private:
    void userMove(double position);

    Kind   m_kind;
    double m_pos = 0.0;
    double m_rest = 0.0;
    bool   m_held = false;
    double m_pressPos = 0.0;
    qreal  m_pressX = 0.0;
};

// The M and S buttons, the colour chip and the "Edited" badge: small painted
// buttons. Not Q_OBJECTs (QAbstractButton's own signals are all they need).
class LaneToggle : public QAbstractButton {
public:
    LaneToggle(const QString &letter, const QColor &onColor, QWidget *parent = nullptr);

protected:
    void enterEvent(QEnterEvent *) override { update(); }
    void leaveEvent(QEvent *) override { update(); }
    void paintEvent(QPaintEvent *event) override;

private:
    QString m_letter;
    QColor  m_on;
};

class LaneChip : public QAbstractButton {
public:
    explicit LaneChip(QWidget *parent = nullptr);
    void setChip(const QColor &color, int number);

protected:
    void enterEvent(QEnterEvent *) override { update(); }
    void leaveEvent(QEvent *) override { update(); }
    void paintEvent(QPaintEvent *event) override;

private:
    QColor m_color;
    int    m_number = 0;
};

class LaneBadge : public QAbstractButton {
public:
    explicit LaneBadge(QWidget *parent = nullptr);
    void setShort(bool on) { m_short = on; update(); }

protected:
    void enterEvent(QEnterEvent *) override { update(); }
    void leaveEvent(QEvent *) override { update(); }
    void paintEvent(QPaintEvent *event) override;

private:
    bool m_short = false;
};

// One stem: its strip (colour chip, name, M, S, level, pan, meter) and its
// waveform over the shared timeline. Click the waveform to move the playhead,
// drag to select a range, double-click to open the stem in the audio editor.
class StemLane : public QWidget {
    Q_OBJECT
public:
    enum class Menu { Everything, Colour, Edits };
    using PeakSource = std::function<bool(int stem, qint64 from, qint64 to, int buckets, QVector<float> *minMax)>;

    StemLane(int index, RecordingTimeline *timeline, QWidget *parent = nullptr);

    int index() const { return m_index; }
    void setStem(const record::StemMix &stem);
    const record::StemMix &stem() const { return m_stem; }

    void setPeakSource(PeakSource source) { m_peakSource = std::move(source); invalidatePeaks(); }
    void invalidatePeaks();
    void setBuildProgress(double progress);         // < 1 = the waveform isn't drawn yet
    bool isBuilding() const { return m_building; }  // the last paint had no waveform to draw
    void setMarkers(const QVector<TimelineMarker> *markers) { m_markers = markers; update(); }

    void setLaneHeight(int height);
    void setCurrent(bool current);
    bool isCurrent() const { return m_current; }
    // Not heard right now: muted, or another stem is soloed.
    void setSilenced(bool silenced);
    void setLevel(float linearPeak);                // while playing, ~30 Hz
    void resetMeter();

    QRect waveRect() const;

signals:
    // The stem as the strip now has it (the window passes it to the session).
    void stemChanged(int index, const quewi::record::StemMix &stem);
    // A drag on a fader: everything between these is one change to undo.
    void gestureStarted();
    void gestureFinished();
    void activated(int index);
    void editRequested(int index);
    void menuRequested(int index, const QPoint &globalPos, quewi::ui::StemLane::Menu menu);
    void seekRequested(qint64 sample);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void layoutStrip();
    void paintWave(QPainter &p, const QRect &clip);
    void paintMeter(QPainter &p);
    QRect meterRect() const;
    void commit();

    int m_index;
    RecordingTimeline *m_timeline;
    record::StemMix m_stem;
    PeakSource m_peakSource;
    const QVector<TimelineMarker> *m_markers = nullptr;

    LaneChip   *m_chip = nullptr;
    QLineEdit  *m_name = nullptr;
    LaneBadge  *m_badge = nullptr;
    LaneToggle *m_mute = nullptr;
    LaneToggle *m_solo = nullptr;
    LaneSlider *m_gain = nullptr;
    LaneSlider *m_pan = nullptr;
    LaneToggle *m_more = nullptr;
    QRect       m_gainTextRect;

    // The waveform as last fetched, one min/max pair per pixel column.
    QVector<float> m_peaks;
    qint64 m_peaksStart = -1;
    double m_peaksSpp = 0.0;
    int    m_peaksWidth = 0;
    bool   m_building = false;
    double m_buildProgress = 1.0;

    bool   m_current = false;
    bool   m_silenced = false;
    float  m_level = 0.f;
    float  m_peakHold = 0.f;
    int    m_peakHoldTicks = 0;
    bool   m_clipped = false;

    bool   m_pressed = false;
    bool   m_dragging = false;
    int    m_pressX = 0;
    qint64 m_pressSample = 0;
};

// "Export from this recording": separate stem files, one stereo mix, or one
// multitrack file — of the whole take or the selection. Shows why it can't
// export right where the Export button is, then progress, then where the
// files went.
class RecordingExportDialog : public QDialog {
    Q_OBJECT
public:
    explicit RecordingExportDialog(record::RecordingSession *session, QWidget *parent = nullptr);

    // The range selected in the window (to <= from = nothing selected).
    void setSelection(qint64 from, qint64 to);

    void setKind(record::ExportRequest::Kind kind);
    record::ExportRequest::Kind kind() const;
    void setChosenStems(const QVector<int> &stems);
    QVector<int> chosenStems() const;
    void setOnlySelection(bool on);
    void setApplyEdits(bool on);
    void setFloat32(bool on);
    void setFolder(const QString &folder);          // Stems
    void setFilePath(const QString &path);          // Mixdown / Multitrack
    QString folder() const { return m_folder; }

    // What Export would ask the session for right now, and why it can't ("" = it can).
    record::ExportRequest request() const;
    QString whyNot() const;
    // Where the last finished export put its files ("" = none yet).
    QString finishedFolder() const { return m_revealPath; }

public slots:
    void startExport();
    void refresh();

signals:
    void exportStarted(const quewi::record::ExportRequest &request);

protected:
    void closeEvent(QCloseEvent *event) override;
    void reject() override;

private:
    void rebuildStemList();
    void setBusy(bool busy);
    QString currentTarget() const;
    void chooseTarget();

    record::RecordingSession *m_session;
    qint64 m_selFrom = 0, m_selTo = 0;
    QString m_folder;
    QString m_mixPath;
    QString m_multiPath;
    QString m_revealPath;
    bool m_busy = false;            // an export this dialog started is running

    QRadioButton *m_kindStems = nullptr;
    QRadioButton *m_kindMix = nullptr;
    QRadioButton *m_kindMulti = nullptr;
    QWidget      *m_stemBox = nullptr;
    QLabel       *m_stemCount = nullptr;
    QListWidget  *m_stemList = nullptr;
    QLabel       *m_mixNote = nullptr;
    QRadioButton *m_rangeWhole = nullptr;
    QRadioButton *m_rangeSelection = nullptr;
    QRadioButton *m_editsApplied = nullptr;
    QRadioButton *m_editsRaw = nullptr;
    QRadioButton *m_format24 = nullptr;
    QRadioButton *m_formatFloat = nullptr;
    QLabel       *m_targetCaption = nullptr;
    QLabel       *m_target = nullptr;
    QPushButton  *m_choose = nullptr;
    QLabel       *m_whyNot = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel       *m_status = nullptr;
    QPushButton  *m_reveal = nullptr;
    QPushButton  *m_export = nullptr;
    QPushButton  *m_close = nullptr;
};

} // namespace quewi::ui
