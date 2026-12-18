#include "ui/RecordingWindow.h"

#include "audio/AudioEditorModel.h"
#include "ui/EditorChrome.h"
#include "ui/Theme.h"

#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QStyle>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace quewi::ui {

using record::ExportRequest;
using record::RecordingSession;
using record::StemMix;

namespace {

constexpr int kMeterMs = 33;
constexpr int kScrollUnit = 16;         // pixels per scroll-bar step (keeps a 3 h take inside an int)
constexpr int kMarkerRole = Qt::UserRole + 1;

const QString kMono = QStringLiteral(
    "'JetBrains Mono','Cascadia Mono','Consolas','SF Mono','Menlo','DejaVu Sans Mono','Liberation Mono',monospace");

// The list of lanes scrolls with the wheel and its bar; the arrow keys belong
// to the window (move between stems), so they aren't eaten here.
class LaneScroll : public QScrollArea {
public:
    using QScrollArea::QScrollArea;

protected:
    void keyPressEvent(QKeyEvent *event) override { event->ignore(); }
};

// A one-line label that elides instead of forcing the window wider.
class ElideLabel : public QLabel {
public:
    explicit ElideLabel(QWidget *parent = nullptr) : QLabel(parent)
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setMinimumWidth(60);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setPen(palette().color(QPalette::WindowText));
        p.drawText(contentsRect(), int(alignment()) | Qt::TextSingleLine,
                   fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
    }
};

QLabel *caps(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text.toUpper(), parent);
    l->setStyleSheet(QStringLiteral("color:%1; font-size:11px; font-weight:600; letter-spacing:0.08em;")
                         .arg(Theme::tokens().ink60.name()));
    return l;
}

QFrame *hairline(QWidget *parent, bool vertical = false)
{
    auto *f = new QFrame(parent);
    if (vertical) f->setFixedWidth(1); else f->setFixedHeight(1);
    f->setStyleSheet(QStringLiteral("background:%1; border:none;").arg(Theme::tokens().divider.name()));
    return f;
}

// Transport glyphs the shared editor icons don't have.
QIcon transportIcon(const QString &name)
{
    const int sz = 18;
    QPixmap pm(sz, sz);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor ink = Theme::tokens().ink100;
    const auto tri = [&](qreal tip, qreal base) {       // a triangle pointing from base to tip
        QPainterPath path;
        path.moveTo(tip, 9);
        path.lineTo(base, 4);
        path.lineTo(base, 14);
        path.closeSubpath();
        p.fillPath(path, ink);
    };
    if (name == QLatin1String("start")) {
        p.fillRect(QRectF(3.5, 4, 2, 10), ink);
        tri(6.5, 14.5);
    } else if (name == QLatin1String("prev")) {
        tri(2.5, 9);
        tri(9, 15.5);
    } else if (name == QLatin1String("next")) {
        tri(15.5, 9);
        tri(9, 2.5);
    } else if (name == QLatin1String("follow")) {
        p.setPen(QPen(ink, 1.5));
        p.drawLine(QPointF(9, 3), QPointF(9, 15));
        tri(16, 11.5);
        p.fillRect(QRectF(2, 8.25, 5, 1.5), ink);
    }
    return QIcon(pm);
}

QIcon dotIcon(const QColor &c)
{
    QPixmap pm(12, 12);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(QRectF(2.5, 2.5, 7, 7));
    return QIcon(pm);
}

QIcon swatchIcon(const QColor &c)
{
    QPixmap pm(16, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawRoundedRect(QRectF(1, 2, 14, 12), 3, 3);
    return QIcon(pm);
}

QString rateText(int hz)
{
    return hz % 1000 == 0 ? RecordingWindow::tr("%1 kHz").arg(hz / 1000)
                          : RecordingWindow::tr("%1 kHz").arg(QString::number(hz / 1000.0, 'f', 1));
}

QString shortName(const QString &name, int max = 22)
{
    return name.size() > max ? name.left(max - 1) + QChar(0x2026) : name;
}

QToolButton *toolButton(const QString &objectName, const QIcon &icon, const QString &tip, QWidget *parent)
{
    auto *b = new QToolButton(parent);
    b->setObjectName(objectName);
    b->setIcon(icon);
    b->setIconSize(QSize(18, 18));
    b->setToolTip(tip);
    b->setAccessibleName(tip);
    b->setFocusPolicy(Qt::TabFocus);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────

RecordingWindow::RecordingWindow(RecordingSession *session, QWidget *parent)
    : QWidget(parent, Qt::Window)
    , m_session(session)
{
    Q_ASSERT(session);
    const auto &t = Theme::tokens();
    setObjectName(QStringLiteral("recordingWindow"));
    setWindowTitle(tr("Recording"));
    setMinimumSize(900, 520);
    resize(1320, 820);

    // Local rules for the pieces the app theme has no vocabulary for.
    setStyleSheet(QStringLiteral(
        "QFrame#rwHeader { background:%1; border:none; }"
        "QFrame#rwTransport { background:%2; border:none; }"
        "QFrame#rwSelectionBar { background:%1; border:none; }"
        "QWidget#rwCorner { background:%1; }"
        "QWidget#rwLaneHost { background:%2; }"
        "QWidget#rwMarkerPanel { background:%1; }"
        "QScrollArea#rwLanes { background:%2; border:none; }"
        "QLineEdit#stemName { background:transparent; border:1px solid transparent; border-radius:3px;"
        "  padding:0px 4px; min-height:0px; }"
        "QLineEdit#stemName:hover { border:1px solid %3; }"
        "QLineEdit#stemName:focus { border:1px solid %4; background:%5; padding:0px 4px; }"
        "QPushButton[rwQuick=\"true\"] { padding:3px 10px; min-height:18px; font-size:12px; }"
        "QPushButton[rwQuick=\"true\"]:focus { padding:2px 9px; }"
        "QPushButton#rwHidden { padding:0px 8px; min-height:0px; font-size:11px; }"
        "QPushButton#rwHidden:focus { padding:0px 7px; }"
        "QPushButton[rwPrimary=\"true\"] { border:1px solid %6; font-weight:600; }"
        "QPushButton[rwPrimary=\"true\"]:focus { border:2px solid %4; }"
        "QPushButton[rwPrimary=\"true\"]:disabled { border:1px solid %7; }"
        "QPushButton[rwBar=\"true\"] { padding:5px 12px; min-height:20px; }"
        "QPushButton[rwBar=\"true\"]:focus { padding:4px 11px; }"
        "QTreeWidget#rwMarkers { background:%1; border:none; font-size:13px; }"
        "QTreeWidget#rwMarkers::item { padding:3px 2px; }"
        "QLineEdit#rwMarkerSearch { padding:4px 8px; min-height:20px; }"
        "QLineEdit#rwMarkerSearch:focus { padding:3px 7px; }"
        "QLabel#rwTimecode { font-family:%8; font-size:30px; font-weight:600; color:%9; }"
        "QToolButton#rwPlay { border:1px solid %3; padding:6px 16px; }"
        "QToolButton#rwPlay:hover { border:1px solid %6; }"
        "QToolButton#rwPlay[playing=\"true\"] { border:1px solid %6; background:%5; }"
        "QToolButton#rwLoop:checked, QToolButton#rwFollow:checked { border:1px solid %6; color:%6; }"
        "QToolButton[rwText=\"true\"] { padding:4px 10px; font-size:12px; }")
        .arg(t.bgPanel.name(), t.bgDeep.name(), t.outline.name(), t.outlineFocus.name(), t.bgInteractive.name(),
             t.accent.name(), t.divider.name(), kMono, t.ink100.name()));

    m_timeline = new RecordingTimeline(this);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(buildHeader());
    root->addWidget(hairline(this));
    root->addWidget(buildTransport());
    root->addWidget(buildNotice());
    root->addWidget(hairline(this));

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setObjectName(QStringLiteral("rwSplitter"));
    m_splitter->setChildrenCollapsible(false);
    m_splitter->setHandleWidth(1);
    m_splitter->addWidget(buildTimeline());
    m_splitter->addWidget(buildMarkerPanel());
    m_splitter->setStretchFactor(0, 1);
    m_splitter->setStretchFactor(1, 0);
    m_splitter->setSizes({1040, 280});
    root->addWidget(m_splitter, 1);
    root->addWidget(hairline(this));
    root->addWidget(buildSelectionBar());

    // ── Timeline ↔ window ─────────────────────────────────────────────
    connect(m_timeline, &RecordingTimeline::viewChanged, this, [this] { updateScrollBar(); updateTransport(); });
    connect(m_timeline, &RecordingTimeline::selectionChanged, this, [this] {
        updateSelectionBar();
        applyLoop();
        if (m_export) m_export->setSelection(m_timeline->selectionFrom(), m_timeline->selectionTo());
    });
    connect(m_timeline, &RecordingTimeline::playheadChanged, this, [this] { updateReadout(); });

    // ── Session → window ──────────────────────────────────────────────
    connect(m_session, &RecordingSession::stemsChanged, this, &RecordingWindow::syncLanes);
    connect(m_session, &RecordingSession::dirtyChanged, this, &RecordingWindow::updateDirty);
    connect(m_session, &RecordingSession::peakCacheChanged, this, [this](double progress) {
        for (StemLane *lane : std::as_const(m_lanes)) {
            lane->setBuildProgress(progress);
            if (progress >= 1.0) lane->invalidatePeaks();
        }
    });
    connect(m_session, &RecordingSession::playheadMoved, this, [this](qint64 sample) {
        m_timeline->setPlayhead(sample);
        if (!m_follow || !m_session->isPlaying()) return;
        const double x = m_timeline->xForSample(sample);
        const int w = m_timeline->viewWidth();
        if (x < 0 || x > w * 0.94)
            m_timeline->setViewStart(sample - qint64(w * 0.06 * m_timeline->samplesPerPixel()));
    });
    connect(m_session, &RecordingSession::playingChanged, this, [this](bool playing) {
        if (playing) m_meterTimer->start();
        else {
            m_meterTimer->stop();
            for (StemLane *lane : std::as_const(m_lanes)) lane->resetMeter();
        }
        updateTransport();
    });
    connect(m_session, &RecordingSession::exportProgress, this, [this](double progress, const QString &what) {
        if (m_export && m_export->isVisible()) return;      // the dialog is showing it
        showNotice(Notice::Info, what.isEmpty() ? tr("Exporting…") : tr("Exporting — %1").arg(what), {}, progress);
    });
    connect(m_session, &RecordingSession::exportFinished, this,
            [this](bool ok, const QString &message, const QStringList &files) {
        if (m_export && m_export->isVisible()) { showNotice(Notice::None, {}); return; }
        const QString text = !message.isEmpty() ? message : (ok ? tr("Export finished.") : tr("The export didn't finish."));
        showNotice(ok ? Notice::Good : Notice::Error, text, ok && !files.isEmpty() ? files.first() : QString());
    });

    m_meterTimer = new QTimer(this);
    m_meterTimer->setInterval(kMeterMs);
    connect(m_meterTimer, &QTimer::timeout, this, [this] {
        const QVector<float> levels = m_session->takeLevels();
        for (StemLane *lane : std::as_const(m_lanes)) lane->setLevel(levels.value(lane->index(), 0.f));
    });

    // ── Keys ──────────────────────────────────────────────────────────
    installEditorSpaceKey(this, [this] { togglePlay(); });
    const auto key = [this](const QKeySequence &seq, auto slot) {
        auto *s = new QShortcut(seq, this);
        s->setContext(Qt::WindowShortcut);
        connect(s, &QShortcut::activated, this, slot);
    };
    key(QKeySequence::Save, [this] { save(); });
    key(QKeySequence::Undo, [this] { if (auto *u = m_session->undoStack()) u->undo(); });
    key(QKeySequence::Redo, [this] { if (auto *u = m_session->undoStack()) u->redo(); });
    key(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), [this] { if (auto *u = m_session->undoStack()) u->redo(); });
    key(QKeySequence(Qt::CTRL | Qt::Key_E), [this] { showExport(); });
    key(QKeySequence(Qt::CTRL | Qt::Key_0), [this] { zoomToFit(); });
    key(QKeySequence(Qt::CTRL | Qt::Key_Equal), [this] { zoomIn(); });
    key(QKeySequence(Qt::CTRL | Qt::Key_Minus), [this] { zoomOut(); });

    refresh();
}

RecordingWindow::~RecordingWindow() = default;

// ── Header: which take this is ───────────────────────────────────────────

QWidget *RecordingWindow::buildHeader()
{
    const auto &t = Theme::tokens();
    auto *header = new QFrame(this);
    header->setObjectName(QStringLiteral("rwHeader"));
    auto *lay = new QHBoxLayout(header);
    lay->setContentsMargins(20, 14, 20, 13);
    lay->setSpacing(26);

    auto *nameBox = new QVBoxLayout();
    nameBox->setSpacing(2);
    auto *name = new ElideLabel(header);
    name->setObjectName(QStringLiteral("rwName"));
    name->setStyleSheet(QStringLiteral("font-size:20px; font-weight:600; color:%1;").arg(t.ink100.name()));
    m_name = name;
    auto *sub = new ElideLabel(header);
    sub->setObjectName(QStringLiteral("rwSub"));
    sub->setStyleSheet(QStringLiteral("font-size:13px; color:%1;").arg(t.ink60.name()));
    m_sub = sub;
    nameBox->addWidget(m_name);
    nameBox->addWidget(m_sub);
    lay->addLayout(nameBox, 1);

    const auto stat = [&](const QString &title, const QString &objectName, const QString &tip) {
        auto *box = new QVBoxLayout();
        box->setSpacing(1);
        auto *c = caps(title, header);
        auto *v = new QLabel(header);
        v->setObjectName(objectName);
        v->setStyleSheet(QStringLiteral("font-family:%1; font-size:15px; color:%2;").arg(kMono, t.ink100.name()));
        v->setToolTip(tip);
        c->setToolTip(tip);
        box->addWidget(c);
        box->addWidget(v);
        lay->addLayout(box);
        return v;
    };
    m_length = stat(tr("Length"), QStringLiteral("rwLength"), tr("How long the recording is."));
    m_startsAt = stat(tr("Starts at"), QStringLiteral("rwStartsAt"), tr("The timecode of the first moment of the recording."));
    m_format = stat(tr("Recorded as"), QStringLiteral("rwFormat"), tr("The sample rate and bit depth of the recorded file."));
    m_stemTotal = stat(tr("Stems"), QStringLiteral("rwStemTotal"),
                       tr("How many stems are inside this one recording. Each was one console channel."));

    auto *saveRow = new QHBoxLayout();
    saveRow->setSpacing(8);
    m_dirtyDot = new QLabel(header);
    m_dirtyDot->setObjectName(QStringLiteral("rwDirtyDot"));
    m_dirtyDot->setFixedSize(8, 8);
    m_dirtyText = new QLabel(header);
    m_dirtyText->setObjectName(QStringLiteral("rwDirtyText"));
    m_dirtyText->setStyleSheet(QStringLiteral("font-size:12px; color:%1;").arg(t.ink60.name()));
    saveRow->addWidget(m_dirtyDot, 0, Qt::AlignVCenter);
    saveRow->addWidget(m_dirtyText, 0, Qt::AlignVCenter);
    saveRow->addSpacing(4);
    m_save = new QPushButton(tr("Save"), header);
    m_save->setObjectName(QStringLiteral("rwSave"));
    m_save->setProperty("rwBar", true);
    m_save->setToolTip(tr("Save the names, levels, mutes and edits next to the recording. "
                          "The recorded audio is never changed. Also saved when you close this window. (Ctrl+S)"));
    connect(m_save, &QPushButton::clicked, this, [this] { save(); });
    saveRow->addWidget(m_save);
    m_exportButton = new QPushButton(tr("Export…"), header);
    m_exportButton->setObjectName(QStringLiteral("rwExport"));
    m_exportButton->setProperty("rwBar", true);
    m_exportButton->setProperty("rwPrimary", true);
    m_exportButton->setToolTip(tr("Make audio files from this recording: a file for each stem, one stereo mix, "
                                  "or one multitrack file. (Ctrl+E)"));
    connect(m_exportButton, &QPushButton::clicked, this, [this] { showExport(); });
    saveRow->addWidget(m_exportButton);
    lay->addLayout(saveRow);
    return header;
}

// ── Transport: play, where we are, how close in ──────────────────────────

QWidget *RecordingWindow::buildTransport()
{
    const auto &t = Theme::tokens();
    auto *bar = new QFrame(this);
    bar->setObjectName(QStringLiteral("rwTransport"));
    auto *lay = new QHBoxLayout(bar);
    lay->setContentsMargins(16, 8, 16, 8);
    lay->setSpacing(4);

    m_toStart = toolButton(QStringLiteral("rwToStart"), transportIcon(QStringLiteral("start")),
                           tr("Back to the start of the recording (Home)"), bar);
    connect(m_toStart, &QToolButton::clicked, this, &RecordingWindow::returnToStart);
    m_prev = toolButton(QStringLiteral("rwPrevMarker"), transportIcon(QStringLiteral("prev")),
                        tr("Jump to the previous marker (,)"), bar);
    connect(m_prev, &QToolButton::clicked, this, &RecordingWindow::previousMarker);
    m_play = toolButton(QStringLiteral("rwPlay"), makeEditorIcon(QStringLiteral("play")), tr("Play (Space)"), bar);
    connect(m_play, &QToolButton::clicked, this, &RecordingWindow::togglePlay);
    m_next = toolButton(QStringLiteral("rwNextMarker"), transportIcon(QStringLiteral("next")),
                        tr("Jump to the next marker (.)"), bar);
    connect(m_next, &QToolButton::clicked, this, &RecordingWindow::nextMarker);
    m_loopButton = toolButton(QStringLiteral("rwLoop"), makeEditorIcon(QStringLiteral("loop")),
                              tr("Loop: keep playing the selected part round and round (L)"), bar);
    m_loopButton->setCheckable(true);
    connect(m_loopButton, &QToolButton::clicked, this, &RecordingWindow::setLoopSelection);
    lay->addWidget(m_toStart);
    lay->addWidget(m_prev);
    lay->addWidget(m_play);
    lay->addWidget(m_next);
    lay->addWidget(m_loopButton);
    lay->addSpacing(18);

    m_tc = new QLabel(QStringLiteral("--:--:--:--"), bar);
    m_tc->setObjectName(QStringLiteral("rwTimecode"));
    m_tc->setToolTip(tr("The timecode at the playhead."));
    lay->addWidget(m_tc, 0, Qt::AlignVCenter);
    lay->addSpacing(12);
    m_since = new QLabel(bar);
    m_since->setObjectName(QStringLiteral("rwSince"));
    m_since->setStyleSheet(QStringLiteral("font-size:12px; color:%1;").arg(t.ink60.name()));
    m_since->setToolTip(tr("How far into the recording the playhead is."));
    lay->addWidget(m_since, 0, Qt::AlignVCenter);
    lay->addStretch(1);

    m_followButton = new QToolButton(bar);
    m_followButton->setObjectName(QStringLiteral("rwFollow"));
    m_followButton->setProperty("rwText", true);
    m_followButton->setText(tr("Follow"));
    m_followButton->setCheckable(true);
    m_followButton->setChecked(m_follow);
    m_followButton->setFocusPolicy(Qt::TabFocus);
    m_followButton->setToolTip(tr("Follow: while playing, keep the playhead on screen. "
                                  "Turn it off to look somewhere else while it plays. (F)"));
    connect(m_followButton, &QToolButton::clicked, this, &RecordingWindow::setFollowsPlayhead);
    lay->addWidget(m_followButton);
    lay->addSpacing(10);

    m_zoomOut = toolButton(QStringLiteral("rwZoomOut"), makeEditorIcon(QStringLiteral("zoomOut")),
                           tr("See more of the show (Ctrl+−, or Ctrl+wheel)"), bar);
    connect(m_zoomOut, &QToolButton::clicked, this, &RecordingWindow::zoomOut);
    m_zoomIn = toolButton(QStringLiteral("rwZoomIn"), makeEditorIcon(QStringLiteral("zoomIn")),
                          tr("Look closer (Ctrl+=, or Ctrl+wheel)"), bar);
    connect(m_zoomIn, &QToolButton::clicked, this, &RecordingWindow::zoomIn);
    m_zoomFit = toolButton(QStringLiteral("rwZoomFit"), makeEditorIcon(QStringLiteral("zoomFit")),
                           tr("Show the whole recording (Ctrl+0)"), bar);
    connect(m_zoomFit, &QToolButton::clicked, this, &RecordingWindow::zoomToFit);
    lay->addWidget(m_zoomOut);
    lay->addWidget(m_zoomIn);
    lay->addWidget(m_zoomFit);
    return bar;
}

// ── Notice: one line that says what's happening. Never a popup. ──────────

QWidget *RecordingWindow::buildNotice()
{
    m_notice = new QFrame(this);
    m_notice->setObjectName(QStringLiteral("rwNotice"));
    auto *lay = new QHBoxLayout(m_notice);
    lay->setContentsMargins(16, 7, 12, 7);
    lay->setSpacing(12);
    m_noticeText = new QLabel(m_notice);
    m_noticeText->setObjectName(QStringLiteral("rwNoticeText"));
    m_noticeText->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lay->addWidget(m_noticeText);
    m_noticeProgress = new QProgressBar(m_notice);
    m_noticeProgress->setObjectName(QStringLiteral("rwNoticeProgress"));
    m_noticeProgress->setRange(0, 1000);
    m_noticeProgress->setTextVisible(false);
    m_noticeProgress->setFixedSize(220, 6);
    lay->addWidget(m_noticeProgress, 0, Qt::AlignVCenter);
    lay->addStretch(1);
    m_noticeReveal = new QPushButton(tr("Show in folder"), m_notice);
    m_noticeReveal->setObjectName(QStringLiteral("rwNoticeReveal"));
    m_noticeReveal->setProperty("rwQuick", true);
    connect(m_noticeReveal, &QPushButton::clicked, this, [this] {
        if (!m_revealPath.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_revealPath).absolutePath()));
    });
    lay->addWidget(m_noticeReveal);
    auto *dismiss = new QPushButton(tr("Dismiss"), m_notice);
    dismiss->setObjectName(QStringLiteral("rwNoticeDismiss"));
    dismiss->setProperty("rwQuick", true);
    connect(dismiss, &QPushButton::clicked, this, [this] { showNotice(Notice::None, {}); });
    lay->addWidget(dismiss);
    m_notice->hide();
    return m_notice;
}

void RecordingWindow::showNotice(Notice kind, const QString &text, const QString &revealPath, double progress)
{
    const auto &t = Theme::tokens();
    if (kind == Notice::None || text.isEmpty()) { m_notice->hide(); return; }
    QColor edge = t.loaded;
    if (kind == Notice::Good) edge = t.running;
    else if (kind == Notice::Warn) edge = t.warn;
    else if (kind == Notice::Error) edge = t.err;
    m_notice->setStyleSheet(QStringLiteral(
        "QFrame#rwNotice { background:%1; border:none; border-left:4px solid %2; }"
        "QLabel#rwNoticeText { color:%3; font-size:13px; font-weight:600; }")
        .arg(t.bgRow.name(), edge.name(),
             (kind == Notice::Good || kind == Notice::Info ? t.ink100 : edge.lighter(118)).name()));
    m_noticeText->setText(text);
    m_noticeProgress->setVisible(progress >= 0.0);
    if (progress >= 0.0) m_noticeProgress->setValue(int(std::clamp(progress, 0.0, 1.0) * 1000.0));
    m_revealPath = revealPath;
    m_noticeReveal->setVisible(!revealPath.isEmpty());
    m_notice->show();
}

// ── Timeline: the ruler, a lane per stem, the scroll bar ─────────────────

QWidget *RecordingWindow::buildTimeline()
{
    const auto &t = Theme::tokens();
    auto *panel = new QWidget(this);
    auto *lay = new QVBoxLayout(panel);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);

    auto *scroll = new LaneScroll(panel);
    m_laneScroll = scroll;
    scroll->setObjectName(QStringLiteral("rwLanes"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    scroll->setFocusPolicy(Qt::NoFocus);
    const int barW = scroll->verticalScrollBar()->sizeHint().width();

    // The corner over the stem strips: how many stems, and how tall the lanes are.
    auto *rulerRow = new QHBoxLayout();
    rulerRow->setContentsMargins(0, 0, 0, 0);
    rulerRow->setSpacing(0);
    auto *corner = new QWidget(panel);
    corner->setObjectName(QStringLiteral("rwCorner"));
    corner->setAttribute(Qt::WA_StyledBackground, true);
    corner->setFixedWidth(kLaneHeaderWidth);
    auto *cl = new QVBoxLayout(corner);
    cl->setContentsMargins(8, 3, 8, 3);
    cl->setSpacing(0);
    auto *ctop = new QHBoxLayout();
    ctop->setSpacing(6);
    m_stemSummary = new QLabel(corner);
    m_stemSummary->setObjectName(QStringLiteral("rwStemSummary"));
    m_stemSummary->setStyleSheet(QStringLiteral("color:%1; font-size:11px; font-weight:600; letter-spacing:0.08em;")
                                     .arg(t.ink60.name()));
    ctop->addWidget(m_stemSummary);
    ctop->addStretch(1);
    m_hiddenButton = new QPushButton(corner);
    m_hiddenButton->setObjectName(QStringLiteral("rwHidden"));
    m_hiddenButton->setProperty("rwQuick", true);
    m_hiddenButton->setFixedHeight(20);
    m_hiddenButton->setToolTip(tr("Stems you've hidden. They're still in the recording, and still exported if you tick them."));
    connect(m_hiddenButton, &QPushButton::clicked, this, &RecordingWindow::showHiddenMenu);
    ctop->addWidget(m_hiddenButton);
    cl->addLayout(ctop);
    auto *cbottom = new QHBoxLayout();
    cbottom->setSpacing(8);
    auto *heightLabel = new QLabel(tr("Lane height"), corner);
    heightLabel->setStyleSheet(QStringLiteral("color:%1; font-size:11px;").arg(t.ink40.name()));
    cbottom->addWidget(heightLabel);
    m_heightSlider = new QSlider(Qt::Horizontal, corner);
    m_heightSlider->setObjectName(QStringLiteral("rwLaneHeight"));
    m_heightSlider->setRange(kLaneHeightMin, kLaneHeightMax);
    m_heightSlider->setValue(m_laneHeight);
    m_heightSlider->setFixedHeight(18);
    m_heightSlider->setToolTip(tr("How tall each stem's lane is. Short lanes fit 64 stems on a screen; "
                                  "taller ones show more of the waveform, a longer level fader and pan."));
    connect(m_heightSlider, &QSlider::valueChanged, this, &RecordingWindow::setLaneHeight);
    cbottom->addWidget(m_heightSlider, 1);
    cl->addLayout(cbottom);
    rulerRow->addWidget(corner);

    m_ruler = new TimelineRuler(m_timeline, panel);
    m_ruler->setObjectName(QStringLiteral("rwRuler"));
    connect(m_ruler, &TimelineRuler::seekRequested, this, &RecordingWindow::jumpTo);
    connect(m_ruler, &TimelineRuler::markerClicked, this, &RecordingWindow::jumpToMarker);
    rulerRow->addWidget(m_ruler, 1);
    auto *rulerPad = new QWidget(panel);
    rulerPad->setObjectName(QStringLiteral("rwCorner"));
    rulerPad->setAttribute(Qt::WA_StyledBackground, true);
    rulerPad->setFixedWidth(barW);
    rulerRow->addWidget(rulerPad);
    lay->addLayout(rulerRow);

    m_laneHost = new QWidget(scroll);
    m_laneHost->setObjectName(QStringLiteral("rwLaneHost"));
    m_laneHost->setAttribute(Qt::WA_StyledBackground, true);
    m_laneLayout = new QVBoxLayout(m_laneHost);
    m_laneLayout->setContentsMargins(0, 0, 0, 0);
    m_laneLayout->setSpacing(0);
    m_empty = new QLabel(m_laneHost);
    m_empty->setObjectName(QStringLiteral("rwEmpty"));
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setWordWrap(true);
    m_empty->setStyleSheet(QStringLiteral("color:%1; font-size:14px; padding:40px;").arg(t.ink40.name()));
    m_laneLayout->addWidget(m_empty);
    m_laneLayout->addStretch(1);
    scroll->setWidget(m_laneHost);
    lay->addWidget(scroll, 1);

    auto *scrollRow = new QHBoxLayout();
    scrollRow->setContentsMargins(0, 0, 0, 0);
    scrollRow->setSpacing(0);
    auto *pad = new QWidget(panel);
    pad->setObjectName(QStringLiteral("rwCorner"));
    pad->setAttribute(Qt::WA_StyledBackground, true);
    pad->setFixedWidth(kLaneHeaderWidth);
    scrollRow->addWidget(pad);
    m_hscroll = new QScrollBar(Qt::Horizontal, panel);
    m_hscroll->setObjectName(QStringLiteral("rwHScroll"));
    connect(m_hscroll, &QScrollBar::valueChanged, this, [this](int value) {
        m_timeline->setViewStart(qint64(double(value) * kScrollUnit * m_timeline->samplesPerPixel()));
    });
    scrollRow->addWidget(m_hscroll, 1);
    auto *pad2 = new QWidget(panel);
    pad2->setFixedWidth(barW);
    scrollRow->addWidget(pad2);
    lay->addLayout(scrollRow);
    return panel;
}

// ── Markers: every GO, marker and dropout, to find a moment by name ───────

QWidget *RecordingWindow::buildMarkerPanel()
{
    const auto &t = Theme::tokens();
    auto *panel = new QWidget(this);
    panel->setObjectName(QStringLiteral("rwMarkerPanel"));
    panel->setAttribute(Qt::WA_StyledBackground, true);
    panel->setMinimumWidth(220);
    auto *outer = new QHBoxLayout(panel);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    outer->addWidget(hairline(panel, true));
    auto *lay = new QVBoxLayout();
    lay->setContentsMargins(12, 10, 8, 8);
    lay->setSpacing(8);
    outer->addLayout(lay, 1);

    auto *top = new QHBoxLayout();
    top->addWidget(caps(tr("Cues and markers"), panel));
    top->addStretch(1);
    m_markerCount = new QLabel(panel);
    m_markerCount->setObjectName(QStringLiteral("rwMarkerCount"));
    m_markerCount->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(t.ink40.name()));
    top->addWidget(m_markerCount);
    lay->addLayout(top);

    m_markerSearch = new QLineEdit(panel);
    m_markerSearch->setObjectName(QStringLiteral("rwMarkerSearch"));
    m_markerSearch->setPlaceholderText(tr("Find a cue or marker…"));
    m_markerSearch->setClearButtonEnabled(true);
    m_markerSearch->setToolTip(tr("Type part of a cue number, a name or a time."));
    connect(m_markerSearch, &QLineEdit::textChanged, this, &RecordingWindow::filterMarkers);
    lay->addWidget(m_markerSearch);

    m_markerList = new QTreeWidget(panel);
    m_markerList->setObjectName(QStringLiteral("rwMarkers"));
    m_markerList->setColumnCount(2);
    m_markerList->setHeaderHidden(true);
    m_markerList->setRootIsDecorated(false);
    m_markerList->setUniformRowHeights(true);
    m_markerList->setAllColumnsShowFocus(true);
    m_markerList->setTextElideMode(Qt::ElideRight);
    m_markerList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_markerList->header()->setStretchLastSection(true);
    m_markerList->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_markerList->setToolTip(tr("Every GO, marker and dropout in the recording. Double-click one to jump there."));
    const auto jump = [this](QTreeWidgetItem *item) {
        if (item) jumpToMarker(item->data(0, kMarkerRole).toInt());
    };
    connect(m_markerList, &QTreeWidget::itemDoubleClicked, this, jump);
    connect(m_markerList, &QTreeWidget::itemActivated, this, jump);
    lay->addWidget(m_markerList, 1);

    m_markersEmpty = new QLabel(panel);
    m_markersEmpty->setObjectName(QStringLiteral("rwMarkersEmpty"));
    m_markersEmpty->setWordWrap(true);
    m_markersEmpty->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(t.ink40.name()));
    lay->addWidget(m_markersEmpty);
    return panel;
}

// ── Selection bar: what's selected, and what to do with it ───────────────

QWidget *RecordingWindow::buildSelectionBar()
{
    const auto &t = Theme::tokens();
    auto *bar = new QFrame(this);
    bar->setObjectName(QStringLiteral("rwSelectionBar"));
    auto *lay = new QHBoxLayout(bar);
    lay->setContentsMargins(16, 8, 16, 8);
    lay->setSpacing(8);

    auto *text = new ElideLabel(bar);
    text->setObjectName(QStringLiteral("rwSelectionText"));
    text->setStyleSheet(QStringLiteral("font-size:13px; color:%1;").arg(t.ink60.name()));
    m_selectionText = text;
    lay->addWidget(m_selectionText, 1);

    const auto button = [&](const QString &name, const QString &label, const QString &tip) {
        auto *b = new QPushButton(label, bar);
        b->setObjectName(name);
        b->setProperty("rwBar", true);
        b->setToolTip(tip);
        lay->addWidget(b);
        return b;
    };
    m_zoomSelection = button(QStringLiteral("rwZoomSelection"), tr("Zoom to selection"),
                             tr("Fill the window with the selected part."));
    connect(m_zoomSelection, &QPushButton::clicked, this, &RecordingWindow::zoomToSelection);
    m_clearSelection = button(QStringLiteral("rwClearSelection"), tr("Clear"), tr("Select nothing again. (Esc)"));
    connect(m_clearSelection, &QPushButton::clicked, this, &RecordingWindow::clearSelection);
    lay->addSpacing(10);
    m_exportSelection = button(QStringLiteral("rwExportSelection"), tr("Export selection…"),
                               tr("Make audio files from just the selected part."));
    connect(m_exportSelection, &QPushButton::clicked, this, [this] { showExport(ExportRequest::Kind::Stems, true); });
    m_makeCue = button(QStringLiteral("rwMakeCue"), tr("Make a cue from selection"),
                       tr("Mix the selected part down to a new audio file and add it to the show as an audio cue — "
                          "for example the band's own version of a song."));
    connect(m_makeCue, &QPushButton::clicked, this, &RecordingWindow::makeCueFromSelection);
    m_editButton = button(QStringLiteral("rwEditStem"), tr("Edit stem…"), QString());
    m_editButton->setProperty("rwPrimary", true);
    connect(m_editButton, &QPushButton::clicked, this, [this] { editStem(); });
    return bar;
}

// ── Reading the session ──────────────────────────────────────────────────

void RecordingWindow::refresh()
{
    m_timeline->setTake(m_session->isOpen() ? m_session->frames() : 0, m_session->sampleRate());
    const record::TakeMeta &meta = m_session->meta();
    const double startOfDay = meta.sampleRate > 0 ? double(meta.timeReference) / meta.sampleRate : 0.0;
    m_ruler->setTimecode([this](qint64 sample) { return m_session->timecodeAt(sample); }, startOfDay);

    // Many stems: start with short lanes so they all fit.
    if (!m_restored && m_session->stemCount() > 16) m_laneHeight = 26;
    {
        const QSignalBlocker block(m_heightSlider);
        m_heightSlider->setValue(m_laneHeight);
    }

    m_current = -1;
    rebuildMarkers();
    rebuildLanes();
    updateHeader();
    updateDirty();
    updateReadout();
    updateTransport();
    updateSelectionBar();
    updateScrollBar();
}

void RecordingWindow::updateHeader()
{
    const bool open = m_session->isOpen();
    const record::TakeMeta &meta = m_session->meta();
    const QString take = QFileInfo(m_session->wavPath()).completeBaseName();
    m_name->setText(open ? take : tr("No recording is open"));
    m_name->setToolTip(open ? QDir::toNativeSeparators(m_session->wavPath()) : QString());
    setWindowTitle(open ? tr("Recording — %1").arg(take) : tr("Recording"));

    QStringList sub;
    if (meta.startLocal.isValid()) sub << QLocale().toString(meta.startLocal, QStringLiteral("ddd d MMM yyyy, HH:mm"));
    if (!meta.info.venue.isEmpty()) sub << meta.info.venue;
    if (!meta.info.performance.isEmpty()) sub << meta.info.performance;
    if (!meta.info.console.isEmpty()) sub << meta.info.console;
    if (meta.recovered) sub << tr("recovered after a crash");
    m_sub->setText(open ? sub.join(QStringLiteral("  ·  ")) : tr("Open a recording from File, or from the Record Show window."));

    m_length->setText(open ? clockText(m_session->seconds()) : QStringLiteral("—"));
    m_startsAt->setText(open ? m_session->timecodeAt(0) : QStringLiteral("—"));
    m_startsAt->setToolTip(open ? tr("The timecode of the first moment of the recording — %1, from %2.")
                                      .arg(tr("%1 fps").arg(record::Timecode::rateLabel(meta.tcRate)),
                                           record::meta::sourceLabel(meta.tcUsed))
                                : QString());
    m_format->setText(open ? QStringLiteral("%1 · %2").arg(rateText(m_session->sampleRate()),
                                 meta.format == record::SampleFormat::Float32 ? tr("32-bit float") : tr("24-bit"))
                           : QStringLiteral("—"));
    m_stemTotal->setText(open ? QString::number(m_session->stemCount()) : QStringLiteral("—"));
    m_exportButton->setEnabled(open);
    updateStemSummary();
}

void RecordingWindow::updateStemSummary()
{
    int hidden = 0;
    for (int i = 0; i < m_session->stemCount(); ++i) hidden += m_session->stem(i).hidden ? 1 : 0;
    const int total = m_session->stemCount();
    m_stemSummary->setText(hidden ? tr("%1 OF %2 STEMS").arg(total - hidden).arg(total)
                           : total == 1 ? tr("1 STEM") : tr("%1 STEMS").arg(total));
    m_hiddenButton->setVisible(hidden > 0);
    m_hiddenButton->setText(tr("%1 hidden").arg(hidden));
}

void RecordingWindow::updateDirty()
{
    const auto &t = Theme::tokens();
    const bool dirty = m_session->isDirty();
    m_dirtyDot->setStyleSheet(QStringLiteral("background:%1; border-radius:4px;")
                                  .arg(dirty ? t.accent.name() : QStringLiteral("transparent")));
    m_dirtyDot->setToolTip(dirty ? tr("There are changes that aren't saved yet.") : QString());
    m_dirtyText->setText(dirty ? tr("Unsaved changes") : QString());
    m_save->setEnabled(dirty);
}

void RecordingWindow::updateReadout()
{
    if (!m_session->isOpen()) {
        m_tc->setText(QStringLiteral("--:--:--:--"));
        m_since->clear();
        return;
    }
    const qint64 at = m_timeline->playhead();
    m_tc->setText(m_session->timecodeAt(at));
    m_since->setText(tr("%1 into the recording").arg(clockText(double(at) / std::max(1, m_session->sampleRate()))));
}

void RecordingWindow::updateTransport()
{
    const bool open = m_session->isOpen();
    const bool playing = m_session->isPlaying();
    m_play->setIcon(makeEditorIcon(playing ? QStringLiteral("stop") : QStringLiteral("play")));
    m_play->setToolTip(playing ? tr("Stop (Space)") : tr("Play from the playhead (Space)"));
    m_play->setAccessibleName(playing ? tr("Stop") : tr("Play"));
    if (m_play->property("playing").toBool() != playing) {
        m_play->setProperty("playing", playing);
        m_play->style()->unpolish(m_play);
        m_play->style()->polish(m_play);
    }
    for (QToolButton *b : {m_toStart, m_prev, m_play, m_next, m_loopButton, m_zoomIn, m_zoomOut, m_zoomFit})
        b->setEnabled(open);
    m_prev->setEnabled(open && !m_markers.isEmpty());
    m_next->setEnabled(open && !m_markers.isEmpty());
    m_zoomFit->setEnabled(open && !m_timeline->isFitted());
    m_zoomOut->setEnabled(open && !m_timeline->isFitted());
    m_zoomIn->setEnabled(open && m_timeline->samplesPerPixel() > m_timeline->minSamplesPerPixel() * 1.001);
}

void RecordingWindow::updateSelectionBar()
{
    const bool open = m_session->isOpen();
    const bool sel = m_timeline->hasSelection();
    if (sel) {
        const double seconds = double(m_timeline->selectionTo() - m_timeline->selectionFrom())
                               / std::max(1, m_session->sampleRate());
        m_selectionText->setText(tr("Selected  %1  to  %2   (%3)")
                                     .arg(m_session->timecodeAt(m_timeline->selectionFrom()),
                                          m_session->timecodeAt(m_timeline->selectionTo()), spanText(seconds)));
    } else {
        m_selectionText->setText(open ? tr("Nothing selected. Drag across the ruler or a waveform to select part of the recording.")
                                      : QString());
    }
    m_zoomSelection->setVisible(sel);
    m_clearSelection->setVisible(sel);
    m_exportSelection->setVisible(sel);
    m_makeCue->setEnabled(sel);
    m_makeCue->setToolTip(sel ? tr("Mix the selected part down to a new audio file and add it to the show as an audio cue — "
                                   "for example the band's own version of a song.")
                              : tr("Select part of the recording first: drag across the ruler or a waveform."));

    const bool haveStem = m_current >= 0 && m_current < m_session->stemCount();
    const QString name = haveStem ? m_session->stem(m_current).name : QString();
    m_editButton->setEnabled(haveStem && !m_editBusy);
    m_editButton->setText(haveStem ? tr("Edit “%1”…").arg(shortName(name)) : tr("Edit stem…"));
    m_editButton->setToolTip(!haveStem ? tr("Click a stem first.")
        : sel ? tr("Open the selected part of “%1” in the audio editor. Your edits are kept with the recording; "
                   "the recorded audio is never changed. (Enter, or double-click its waveform)").arg(name)
              : tr("Open “%1” in the audio editor, the whole recording. Select a part first to edit just that. "
                   "Your edits are kept with the recording; the recorded audio is never changed. "
                   "(Enter, or double-click its waveform)").arg(name));
}

void RecordingWindow::updateScrollBar()
{
    const QSignalBlocker block(m_hscroll);
    const double spp = m_timeline->samplesPerPixel();
    const int w = m_timeline->viewWidth();
    const double totalPx = double(m_timeline->frames()) / spp;
    const int max = std::max(0, int(std::ceil((totalPx - w) / kScrollUnit)));
    m_hscroll->setRange(0, max);
    m_hscroll->setPageStep(std::max(1, w / kScrollUnit));
    m_hscroll->setSingleStep(4);
    m_hscroll->setValue(int(std::llround(double(m_timeline->viewStart()) / spp / kScrollUnit)));
    m_hscroll->setEnabled(max > 0);
}

// ── Markers ──────────────────────────────────────────────────────────────

void RecordingWindow::rebuildMarkers()
{
    m_markers.clear();
    const record::TakeMeta &meta = m_session->meta();
    const int sr = std::max(1, m_session->sampleRate());
    if (m_session->isOpen()) {
        for (const record::Marker &m : meta.markers) {
            TimelineMarker k;
            k.sample = m.sample;
            k.kind = m.kind;
            k.label = record::meta::markerName(m);
            k.timecode = m.timecode.isEmpty() ? m_session->timecodeAt(m.sample) : m.timecode;
            if (m.kind == QLatin1String("go")) k.tone = TimelineMarker::Tone::Go;
            else if (m.kind == QLatin1String("panic") || m.kind == QLatin1String("fadeAll") || m.kind == QLatin1String("stop"))
                k.tone = TimelineMarker::Tone::Alert;
            else if (m.kind == QLatin1String("dropout") || m.kind == QLatin1String("tc"))
                k.tone = TimelineMarker::Tone::Fault;
            else k.tone = TimelineMarker::Tone::Manual;
            if (m.kind == QLatin1String("dropout")) k.label = tr("Dropout");
            if (m.kind == QLatin1String("tc") && m.name.isEmpty()) k.label = tr("Timecode jumped");
            m_markers << k;
        }
        for (const record::DropoutEvent &d : meta.dropouts) {
            // A dropout the recorder also left a marker for is one thing, not two.
            auto same = std::find_if(m_markers.begin(), m_markers.end(), [&](const TimelineMarker &k) {
                return k.kind == QLatin1String("dropout") && std::abs(k.sample - d.sample) <= sr / 10;
            });
            const double lost = double(d.frames) / sr;
            const QString lostText = lost < 1.0 ? tr("%1 ms lost").arg(int(std::lround(lost * 1000.0)))
                                                : tr("%1 lost").arg(spanText(lost));
            const QString why = d.kind == QLatin1String("overflow") ? tr("the drive fell behind")
                              : d.kind == QLatin1String("gap") ? tr("the console's connection stalled") : d.kind;
            const QString label = why.isEmpty() ? tr("Dropout — %1").arg(lostText)
                                                : tr("Dropout — %1, %2").arg(lostText, why);
            if (same != m_markers.end()) {
                same->length = d.frames;
                same->label = label;
                continue;
            }
            TimelineMarker k;
            k.sample = d.sample;
            k.length = d.frames;
            k.kind = QStringLiteral("dropout");
            k.label = label;
            k.timecode = m_session->timecodeAt(d.sample);
            k.tone = TimelineMarker::Tone::Fault;
            m_markers << k;
        }
        std::stable_sort(m_markers.begin(), m_markers.end(),
                         [](const TimelineMarker &a, const TimelineMarker &b) { return a.sample < b.sample; });
    }
    m_ruler->setMarkers(m_markers);

    const auto &t = Theme::tokens();
    m_markerList->clear();
    QFont mono;
    mono.setFamilies({QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
                      QStringLiteral("Menlo"), QStringLiteral("DejaVu Sans Mono")});
    mono.setStyleHint(QFont::Monospace);
    mono.setPixelSize(12);
    for (int i = 0; i < m_markers.size(); ++i) {
        const TimelineMarker &k = m_markers[i];
        auto *item = new QTreeWidgetItem(m_markerList);
        item->setData(0, kMarkerRole, i);
        item->setText(0, k.timecode);
        item->setFont(0, mono);
        item->setForeground(0, t.ink60);
        item->setText(1, k.label);
        item->setIcon(1, dotIcon(markerColor(k.tone)));
        if (k.tone == TimelineMarker::Tone::Fault) item->setForeground(1, markerColor(k.tone).lighter(105));
        item->setToolTip(1, tr("%1 — %2. Double-click to jump there.").arg(k.label, k.timecode));
    }
    filterMarkers();
}

void RecordingWindow::filterMarkers()
{
    const QString needle = m_markerSearch->text().trimmed();
    int shown = 0;
    for (int i = 0; i < m_markerList->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_markerList->topLevelItem(i);
        const TimelineMarker &k = m_markers[item->data(0, kMarkerRole).toInt()];
        const bool match = needle.isEmpty() || k.label.contains(needle, Qt::CaseInsensitive)
                           || k.timecode.contains(needle) || k.kind.contains(needle, Qt::CaseInsensitive);
        item->setHidden(!match);
        shown += match ? 1 : 0;
    }
    const int total = int(m_markers.size());
    m_markerCount->setText(needle.isEmpty() ? QString::number(total) : tr("%1 of %2").arg(shown).arg(total));
    if (total == 0) m_markersEmpty->setText(m_session->isOpen() ? tr("This recording has no markers. GO, Panic and the "
                                                                    "Marker button add them while recording.") : QString());
    else if (shown == 0) m_markersEmpty->setText(tr("Nothing matches “%1”.").arg(needle));
    else m_markersEmpty->setText(tr("Double-click to jump there."));
}

// ── Lanes ────────────────────────────────────────────────────────────────

StemLane *RecordingWindow::laneFor(int stem) const
{
    for (StemLane *lane : m_lanes)
        if (lane->index() == stem) return lane;
    return nullptr;
}

void RecordingWindow::rebuildLanes()
{
    // Taking lanes away moves the keyboard focus to whatever is next, which
    // must not count as the engineer choosing that stem.
    const int keep = m_current;
    const QWidget *focus = focusWidget();
    const bool focusInLanes = focus && m_laneHost->isAncestorOf(focus);
    m_rebuilding = true;
    for (StemLane *lane : std::as_const(m_lanes)) {
        m_laneLayout->removeWidget(lane);
        lane->hide();
        lane->deleteLater();
    }
    m_lanes.clear();

    const double progress = m_session->peakCacheProgress();
    int at = 0;
    for (int i = 0; i < m_session->stemCount(); ++i) {
        if (m_session->stem(i).hidden) continue;
        auto *lane = new StemLane(i, m_timeline, m_laneHost);
        lane->setLaneHeight(m_laneHeight);
        lane->setMarkers(&m_markers);
        lane->setBuildProgress(progress);
        lane->setPeakSource([this](int stem, qint64 from, qint64 to, int buckets, QVector<float> *minMax) {
            return m_session->peaks(stem, from, to, buckets, minMax);
        });
        connect(lane, &StemLane::stemChanged, this, &RecordingWindow::stemEdited);
        connect(lane, &StemLane::gestureStarted, this, [this] { m_gesture = true; });
        connect(lane, &StemLane::gestureFinished, this, [this] {
            m_gesture = false;
            if (m_macroOpen) {
                m_macroOpen = false;
                if (auto *u = m_session->undoStack()) u->endMacro();
            }
        });
        connect(lane, &StemLane::activated, this, &RecordingWindow::setCurrentStem);
        connect(lane, &StemLane::editRequested, this, &RecordingWindow::editStem);
        connect(lane, &StemLane::menuRequested, this, &RecordingWindow::showStemMenu);
        connect(lane, &StemLane::seekRequested, this, &RecordingWindow::jumpTo);
        m_laneLayout->insertWidget(at++, lane);
        m_lanes << lane;
    }
    m_empty->setVisible(m_lanes.isEmpty());
    m_empty->setText(!m_session->isOpen() ? tr("No recording is open.")
                     : m_session->stemCount() == 0 ? tr("This recording has no stems.")
                     : tr("Every stem is hidden. Use the “hidden” button above to bring them back."));

    m_rebuilding = false;
    m_current = keep;
    if (!laneFor(m_current)) m_current = m_lanes.isEmpty() ? -1 : m_lanes.first()->index();
    syncLanes();
    if (focusInLanes)
        if (StemLane *lane = laneFor(m_current)) lane->setFocus(Qt::OtherFocusReason);
}

void RecordingWindow::syncLanes()
{
    // A stem hidden or shown (here, or by undo) changes which lanes exist.
    QVector<int> want;
    for (int i = 0; i < m_session->stemCount(); ++i)
        if (!m_session->stem(i).hidden) want << i;
    QVector<int> have;
    for (StemLane *lane : std::as_const(m_lanes)) have << lane->index();
    if (want != have) { rebuildLanes(); return; }

    bool anySolo = false;
    for (int i = 0; i < m_session->stemCount(); ++i) anySolo = anySolo || m_session->stem(i).solo;
    for (StemLane *lane : std::as_const(m_lanes)) {
        const StemMix &s = m_session->stem(lane->index());
        lane->setStem(s);
        lane->setSilenced(s.mute || (anySolo && !s.solo) || s.gainDb <= -96.0);
        lane->setCurrent(lane->index() == m_current);
    }
    updateStemSummary();
    updateSelectionBar();
}

void RecordingWindow::stemEdited(int index, const StemMix &stem)
{
    if (index < 0 || index >= m_session->stemCount()) return;
    // One drag of a fader is one thing to undo, however many steps it took.
    if (m_gesture && !m_macroOpen) {
        if (auto *u = m_session->undoStack()) {
            u->beginMacro(tr("Change %1").arg(stem.name));
            m_macroOpen = true;
        }
    }
    m_session->setStem(index, stem);
}

void RecordingWindow::setCurrentStem(int stem)
{
    if (m_rebuilding || stem == m_current || !laneFor(stem)) return;
    m_current = stem;
    for (StemLane *lane : std::as_const(m_lanes)) lane->setCurrent(lane->index() == stem);
    if (StemLane *lane = laneFor(stem)) m_laneScroll->ensureWidgetVisible(lane, 0, 2);
    updateSelectionBar();
}

void RecordingWindow::moveCurrent(int by)
{
    if (m_lanes.isEmpty()) return;
    int at = 0;
    for (int i = 0; i < m_lanes.size(); ++i)
        if (m_lanes[i]->index() == m_current) at = i;
    at = std::clamp(at + by, 0, int(m_lanes.size()) - 1);
    setCurrentStem(m_lanes[at]->index());
    m_lanes[at]->setFocus(Qt::OtherFocusReason);
}

void RecordingWindow::setLaneHeight(int height)
{
    height = std::clamp(height, kLaneHeightMin, kLaneHeightMax);
    if (m_heightSlider->value() != height) {
        const QSignalBlocker block(m_heightSlider);
        m_heightSlider->setValue(height);
    }
    if (height == m_laneHeight) return;
    m_laneHeight = height;
    for (StemLane *lane : std::as_const(m_lanes)) lane->setLaneHeight(height);
}

void RecordingWindow::setStemHidden(int stem, bool hidden)
{
    if (stem < 0 || stem >= m_session->stemCount()) return;
    StemMix s = m_session->stem(stem);
    if (s.hidden == hidden) return;
    s.hidden = hidden;
    if (hidden && stem == m_current) {
        // The keyboard moves on to the lane below (or above, at the bottom).
        int next = -1;
        for (StemLane *lane : std::as_const(m_lanes)) {
            if (lane->index() > stem) { next = lane->index(); break; }
            if (lane->index() < stem) next = lane->index();
        }
        m_current = next;
    }
    m_session->setStem(stem, s);
}

void RecordingWindow::showAllStems()
{
    QUndoStack *u = m_session->undoStack();
    if (u) u->beginMacro(tr("Show all stems"));
    for (int i = 0; i < m_session->stemCount(); ++i) setStemHidden(i, false);
    if (u) u->endMacro();
}

void RecordingWindow::setStemColor(int stem, const QColor &color)
{
    if (stem < 0 || stem >= m_session->stemCount()) return;
    StemMix s = m_session->stem(stem);
    s.color = color;
    m_session->setStem(stem, s);
}

void RecordingWindow::soloOnly(int stem)
{
    if (stem < 0 || stem >= m_session->stemCount()) return;
    QUndoStack *u = m_session->undoStack();
    if (u) u->beginMacro(tr("Solo only %1").arg(m_session->stem(stem).name));
    for (int i = 0; i < m_session->stemCount(); ++i) {
        StemMix s = m_session->stem(i);
        const bool want = i == stem;
        if (s.solo == want) continue;
        s.solo = want;
        m_session->setStem(i, s);
    }
    if (u) u->endMacro();
}

void RecordingWindow::revertStemEdits(int stem)
{
    if (stem < 0 || stem >= m_session->stemCount()) return;
    m_session->clearStemEdits(stem);
}

void RecordingWindow::showStemMenu(int stem, const QPoint &globalPos, StemLane::Menu kind)
{
    if (stem < 0 || stem >= m_session->stemCount()) return;
    const StemMix s = m_session->stem(stem);
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName(QStringLiteral("rwStemMenu"));

    const auto addColours = [&](QMenu *into) {
        const QStringList names = {tr("Green"), tr("Blue"), tr("Amber"), tr("Clay"),
                                   tr("Teal"), tr("Sand"), tr("Slate"), tr("Rose")};
        const QVector<QColor> palette = stemPalette();
        for (int i = 0; i < palette.size(); ++i) {
            QAction *a = into->addAction(swatchIcon(palette[i]), names.value(i));
            const QColor c = palette[i];
            connect(a, &QAction::triggered, this, [this, stem, c] { setStemColor(stem, c); });
        }
        into->addSeparator();
        QAction *a = into->addAction(tr("Automatic"));
        connect(a, &QAction::triggered, this, [this, stem] { setStemColor(stem, QColor()); });
    };
    const auto addEdits = [&] {
        QAction *open = menu->addAction(m_timeline->hasSelection()
            ? tr("Open the selected part in the audio editor…") : tr("Open in the audio editor…"));
        open->setEnabled(!m_editBusy);
        connect(open, &QAction::triggered, this, [this, stem] { editStem(stem); });
        if (s.edited()) {
            QAction *revert = menu->addAction(tr("Take the edits off (back to how it was recorded)"));
            connect(revert, &QAction::triggered, this, [this, stem] { revertStemEdits(stem); });
        }
    };

    if (kind == StemLane::Menu::Colour) {
        addColours(menu);
    } else if (kind == StemLane::Menu::Edits) {
        addEdits();
    } else {
        addEdits();
        menu->addSeparator();
        QAction *only = menu->addAction(tr("Solo only this stem"));
        connect(only, &QAction::triggered, this, [this, stem] { soloOnly(stem); });
        QAction *reset = menu->addAction(tr("Level to 0 dB, pan to centre"));
        reset->setEnabled(std::abs(s.gainDb) > 0.01 || std::abs(s.pan) > 0.001);
        connect(reset, &QAction::triggered, this, [this, stem] {
            StemMix m = m_session->stem(stem);
            m.gainDb = 0.0;
            m.pan = 0.0;
            m_session->setStem(stem, m);
        });
        addColours(menu->addMenu(tr("Colour")));
        menu->addSeparator();
        QAction *hide = menu->addAction(tr("Hide this stem"));
        connect(hide, &QAction::triggered, this, [this, stem] { setStemHidden(stem, true); });
    }
    menu->popup(globalPos);
}

void RecordingWindow::showHiddenMenu()
{
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName(QStringLiteral("rwHiddenMenu"));
    for (int i = 0; i < m_session->stemCount(); ++i) {
        const StemMix &s = m_session->stem(i);
        if (!s.hidden) continue;
        QAction *a = menu->addAction(swatchIcon(stemColor(s, i)),
                                     tr("Show %1  %2").arg(i + 1, 2, 10, QLatin1Char('0')).arg(s.name));
        connect(a, &QAction::triggered, this, [this, i] { setStemHidden(i, false); });
    }
    menu->addSeparator();
    connect(menu->addAction(tr("Show all stems")), &QAction::triggered, this, &RecordingWindow::showAllStems);
    menu->popup(m_hiddenButton->mapToGlobal(QPoint(0, m_hiddenButton->height() + 2)));
}

// ── Transport ────────────────────────────────────────────────────────────

void RecordingWindow::applyLoop()
{
    if (m_loop && m_timeline->hasSelection()) m_session->setLoop(m_timeline->selectionFrom(), m_timeline->selectionTo());
    else m_session->setLoop(0, -1);
}

void RecordingWindow::play()
{
    if (!m_session->isOpen()) return;
    applyLoop();
    qint64 from = m_timeline->playhead();
    if (m_loop && m_timeline->hasSelection()
        && (from < m_timeline->selectionFrom() || from >= m_timeline->selectionTo()))
        from = m_timeline->selectionFrom();
    if (from >= m_session->frames()) from = 0;
    m_session->play(from);
}

void RecordingWindow::stop()
{
    m_session->stop();
}

void RecordingWindow::togglePlay()
{
    if (m_session->isPlaying()) stop();
    else play();
}

void RecordingWindow::returnToStart()
{
    jumpTo(0);
}

void RecordingWindow::previousMarker()
{
    // While playing, "previous" a moment after a marker means the one before it,
    // or the button could never get past the marker it just landed on.
    const qint64 slack = m_session->isPlaying() ? m_session->sampleRate() : 0;
    const qint64 at = m_timeline->playhead() - slack;
    qint64 to = 0;
    for (const TimelineMarker &m : std::as_const(m_markers))
        if (m.sample < at) to = m.sample;
    jumpTo(to);
}

void RecordingWindow::nextMarker()
{
    const qint64 at = m_timeline->playhead();
    for (const TimelineMarker &m : std::as_const(m_markers))
        if (m.sample > at) { jumpTo(m.sample); return; }
}

void RecordingWindow::jumpTo(qint64 sample)
{
    if (!m_session->isOpen()) return;
    sample = std::clamp<qint64>(sample, 0, m_session->frames());
    m_timeline->setPlayhead(sample);
    m_timeline->reveal(sample);
    if (m_session->isPlaying()) m_session->play(sample);
    updateReadout();
}

void RecordingWindow::jumpToMarker(int index)
{
    if (index < 0 || index >= m_markers.size()) return;
    jumpTo(m_markers[index].sample);
}

void RecordingWindow::setLoopSelection(bool on)
{
    m_loop = on;
    if (m_loopButton->isChecked() != on) m_loopButton->setChecked(on);
    applyLoop();
}

void RecordingWindow::setFollowsPlayhead(bool on)
{
    m_follow = on;
    if (m_followButton->isChecked() != on) m_followButton->setChecked(on);
    if (on && m_session->isPlaying()) m_timeline->reveal(m_timeline->playhead());
}

// ── View ─────────────────────────────────────────────────────────────────

void RecordingWindow::setSelection(qint64 from, qint64 to)
{
    m_timeline->setSelection(from, to);
}

void RecordingWindow::clearSelection()
{
    m_timeline->clearSelection();
}

void RecordingWindow::zoomIn()
{
    // Around the playhead when it's on screen, otherwise the middle.
    const double x = m_timeline->xForSample(m_timeline->playhead());
    const int w = m_timeline->viewWidth();
    m_timeline->zoomBy(2.0, x >= 0 && x <= w ? x : w / 2.0);
}

void RecordingWindow::zoomOut()
{
    const double x = m_timeline->xForSample(m_timeline->playhead());
    const int w = m_timeline->viewWidth();
    m_timeline->zoomBy(0.5, x >= 0 && x <= w ? x : w / 2.0);
}

void RecordingWindow::zoomToFit()
{
    m_timeline->fit();
}

void RecordingWindow::zoomToSelection()
{
    if (m_timeline->hasSelection()) m_timeline->zoomToRange(m_timeline->selectionFrom(), m_timeline->selectionTo());
}

// ── The audio editor, export, cues, saving ───────────────────────────────

void RecordingWindow::editStem(int stem)
{
    if (stem < 0) stem = m_current;
    if (stem < 0 || stem >= m_session->stemCount() || m_editBusy) return;
    setCurrentStem(stem);
    qint64 from = 0, to = -1;
    if (m_timeline->hasSelection()) {
        from = m_timeline->selectionFrom();
        to = m_timeline->selectionTo();
    }
    const QString name = m_session->stem(stem).name;
    m_editBusy = true;
    updateSelectionBar();
    showNotice(Notice::Info, tr("Getting “%1” ready for the audio editor…").arg(name), {}, 0.0);
    const QPointer<RecordingWindow> self(this);
    m_session->openStemInEditor(
        stem, from, to,
        [self, stem, name](std::shared_ptr<audio::AudioEditorModel> model) {
            if (!self) return;
            self->m_editBusy = false;
            self->updateSelectionBar();
            if (!model) {
                self->showNotice(Notice::Error, tr("“%1” couldn't be opened in the audio editor.").arg(name));
                return;
            }
            self->showNotice(Notice::None, {});
            emit self->editStemRequested(stem, model);
        },
        [self, name](double progress) {
            if (self && self->m_editBusy)
                self->showNotice(Notice::Info, tr("Getting “%1” ready for the audio editor…").arg(name), {}, progress);
        });
}

RecordingExportDialog *RecordingWindow::exportDialog()
{
    if (!m_export) {
        m_export = new RecordingExportDialog(m_session, this);
        m_export->setSelection(m_timeline->selectionFrom(), m_timeline->selectionTo());
    }
    return m_export;
}

ExportRequest RecordingWindow::exportRequest()
{
    return exportDialog()->request();
}

void RecordingWindow::showExport(ExportRequest::Kind kind, bool onlySelection)
{
    if (!m_session->isOpen()) return;
    RecordingExportDialog *dialog = exportDialog();
    if (!dialog->isVisible()) {
        dialog->setKind(kind);
        dialog->setSelection(m_timeline->selectionFrom(), m_timeline->selectionTo());
        dialog->setOnlySelection(onlySelection);
    }
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void RecordingWindow::makeCueFromSelection()
{
    if (!m_timeline->hasSelection()) return;
    emit makeCueRequested(m_timeline->selectionFrom(), m_timeline->selectionTo());
}

bool RecordingWindow::save()
{
    if (!m_session->isOpen()) return false;
    QString error;
    if (!m_session->save(&error)) {
        showNotice(Notice::Error, error.isEmpty() ? tr("The changes couldn't be saved.")
                                                  : tr("The changes couldn't be saved: %1").arg(error));
        return false;
    }
    updateDirty();
    return true;
}

// ── Window events ────────────────────────────────────────────────────────

void RecordingWindow::restoreState()
{
    if (!m_remember) return;
    auto s = m_settingsFile.isEmpty()
        ? std::make_unique<QSettings>(QStringLiteral("ServeGaming"), QStringLiteral("quewi"))
        : std::make_unique<QSettings>(m_settingsFile, QSettings::IniFormat);
    s->beginGroup(QStringLiteral("recordingWindow"));
    if (s->contains(QStringLiteral("size"))) resize(s->value(QStringLiteral("size")).toSize());
    if (s->contains(QStringLiteral("laneHeight"))) setLaneHeight(s->value(QStringLiteral("laneHeight")).toInt());
    if (s->contains(QStringLiteral("splitter"))) m_splitter->restoreState(s->value(QStringLiteral("splitter")).toByteArray());
    setFollowsPlayhead(s->value(QStringLiteral("follow"), true).toBool());
    // The zoom is kept as seconds across a pixel, so it means the same on any take.
    const double secondsPerPixel = s->value(QStringLiteral("secondsPerPixel"), 0.0).toDouble();
    if (!s->value(QStringLiteral("wholeShow"), true).toBool() && secondsPerPixel > 0.0)
        m_timeline->setView(0, secondsPerPixel * m_session->sampleRate());
    s->endGroup();
}

void RecordingWindow::saveState()
{
    if (!m_remember || !m_restored) return;
    auto s = m_settingsFile.isEmpty()
        ? std::make_unique<QSettings>(QStringLiteral("ServeGaming"), QStringLiteral("quewi"))
        : std::make_unique<QSettings>(m_settingsFile, QSettings::IniFormat);
    s->beginGroup(QStringLiteral("recordingWindow"));
    s->setValue(QStringLiteral("size"), size());
    s->setValue(QStringLiteral("laneHeight"), m_laneHeight);
    s->setValue(QStringLiteral("splitter"), m_splitter->saveState());
    s->setValue(QStringLiteral("follow"), m_follow);
    s->setValue(QStringLiteral("wholeShow"), m_timeline->isFitted());
    s->setValue(QStringLiteral("secondsPerPixel"), m_timeline->samplesPerPixel() / std::max(1, m_session->sampleRate()));
    s->endGroup();
    s->sync();
}

void RecordingWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_restored) {
        restoreState();
        m_restored = true;
        if (StemLane *lane = laneFor(m_current)) lane->setFocus(Qt::OtherFocusReason);
    }
}

void RecordingWindow::closeEvent(QCloseEvent *event)
{
    saveState();
    m_session->stop();
    // The mix is small and non-destructive: closing keeps it rather than asking.
    if (m_session->isOpen() && m_session->isDirty()) save();
    QWidget::closeEvent(event);
}

void RecordingWindow::keyPressEvent(QKeyEvent *event)
{
    // Keys that fell through a text field or the marker list aren't for the lanes
    // (Enter in the search box must not open the audio editor).
    const QWidget *focus = focusWidget();
    const bool elsewhere = focus && (qobject_cast<const QLineEdit *>(focus) || focus == m_markerList);
    if (elsewhere || (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
        QWidget::keyPressEvent(event);
        return;
    }
    const auto toggle = [this](bool StemMix::*field) {
        if (m_current < 0 || m_current >= m_session->stemCount()) return;
        StemMix s = m_session->stem(m_current);
        s.*field = !(s.*field);
        m_session->setStem(m_current, s);
    };
    switch (event->key()) {
    case Qt::Key_Up:        moveCurrent(-1); break;
    case Qt::Key_Down:      moveCurrent(+1); break;
    case Qt::Key_M:         toggle(&StemMix::mute); break;
    case Qt::Key_S:         toggle(&StemMix::solo); break;
    case Qt::Key_Return:
    case Qt::Key_Enter:     editStem(); break;
    case Qt::Key_Escape:    clearSelection(); break;
    case Qt::Key_Home:      returnToStart(); break;
    case Qt::Key_Comma:     previousMarker(); break;
    case Qt::Key_Period:    nextMarker(); break;
    case Qt::Key_L:         setLoopSelection(!m_loop); break;
    case Qt::Key_F:         setFollowsPlayhead(!m_follow); break;
    default:
        QWidget::keyPressEvent(event);
        return;
    }
    event->accept();
}

} // namespace quewi::ui
