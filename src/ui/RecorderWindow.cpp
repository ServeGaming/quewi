#include "ui/RecorderWindow.h"

#include "ui/RecorderWidgets.h"
#include "ui/Theme.h"

#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMediaDevices>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace quewi::ui {

using record::InputDevice;
using record::Marker;
using record::RecorderSettings;
using record::SampleFormat;
using record::ShowRecorder;
using record::Timecode;
using record::TimecodeSource;

namespace {

constexpr int kSetupWidth = 332;
constexpr int kChannelColumnMin = 250;     // a channel row needs about this much
constexpr int kChannelRowHeight = 30;
constexpr int kTickMs = 33;                // ~30 Hz meters
constexpr double kLowDiskSeconds = 15 * 60;

const QString kMono = QStringLiteral(
    "'JetBrains Mono','Cascadia Mono','Consolas','SF Mono','Menlo','DejaVu Sans Mono','Liberation Mono',monospace");

// A one-line label that elides instead of forcing the window wider. text()
// still returns the whole string.
class ElideLabel : public QLabel {
public:
    explicit ElideLabel(Qt::TextElideMode mode, QWidget *parent = nullptr)
        : QLabel(parent), m_mode(mode)
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setMinimumWidth(40);
    }
    void setInk(const QColor &c) { m_ink = c; update(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setPen(m_ink.isValid() ? m_ink : Theme::tokens().ink100);
        p.drawText(contentsRect(), int(alignment()) | Qt::TextSingleLine,
                   fontMetrics().elidedText(text(), m_mode, contentsRect().width()));
    }

private:
    Qt::TextElideMode m_mode;
    QColor m_ink;
};

QLabel *sectionTitle(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text.toUpper(), parent);
    l->setStyleSheet(QStringLiteral("color:%1; font-size:11px; font-weight:600; letter-spacing:0.08em;")
                         .arg(Theme::tokens().ink60.name()));
    return l;
}

QLabel *fieldLabel(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text, parent);
    l->setStyleSheet(QStringLiteral("color:%1;").arg(Theme::tokens().ink60.name()));
    return l;
}

QLabel *noteLabel(QWidget *parent)
{
    auto *l = new QLabel(parent);
    l->setWordWrap(true);
    l->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(Theme::tokens().ink60.name()));
    return l;
}

QFrame *hairline(QWidget *parent, bool vertical = false)
{
    auto *f = new QFrame(parent);
    if (vertical) f->setFixedWidth(1); else f->setFixedHeight(1);
    f->setStyleSheet(QStringLiteral("background:%1; border:none;").arg(Theme::tokens().divider.name()));
    return f;
}

QString clock(double seconds)
{
    const qint64 s = qMax<qint64>(0, qint64(seconds));
    return QStringLiteral("%1:%2:%3")
        .arg(s / 3600, 2, 10, QLatin1Char('0'))
        .arg((s / 60) % 60, 2, 10, QLatin1Char('0'))
        .arg(s % 60, 2, 10, QLatin1Char('0'));
}

QString dataSize(qint64 bytes)
{
    return QLocale().formattedDataSize(qMax<qint64>(0, bytes), bytes >= (qint64(1) << 30) ? 1 : 0,
                                       QLocale::DataSizeTraditionalFormat);
}

// "61 h", "2 h 10 min", "14 min" — how long the drive lasts.
QString roughDuration(double seconds)
{
    const qint64 minutes = qint64(seconds / 60.0);
    if (minutes < 1) return RecorderWindow::tr("less than a minute");
    if (minutes < 60) return RecorderWindow::tr("%1 min").arg(minutes);
    const qint64 hours = minutes / 60;
    if (hours >= 10) return RecorderWindow::tr("%1 h").arg(hours);
    const qint64 rest = ((minutes % 60) / 5) * 5;
    return rest ? RecorderWindow::tr("%1 h %2 min").arg(hours).arg(rest) : RecorderWindow::tr("%1 h").arg(hours);
}

QString sourceLabel(TimecodeSource s)
{
    switch (s) {
    case TimecodeSource::TimeOfDay: return RecorderWindow::tr("Time of day");
    case TimecodeSource::FreeRun:   return RecorderWindow::tr("Free run");
    case TimecodeSource::Ltc:       return RecorderWindow::tr("LTC");
    case TimecodeSource::Mtc:       return RecorderWindow::tr("MTC");
    }
    return {};
}

QString rateText(int hz)
{
    return hz % 1000 == 0 ? RecorderWindow::tr("%1 kHz").arg(hz / 1000)
                          : RecorderWindow::tr("%1 kHz").arg(QString::number(hz / 1000.0, 'f', 1));
}

bool folderUsable(const QString &folder)
{
    if (folder.trimmed().isEmpty()) return false;
    const QFileInfo fi(folder);
    return fi.exists() && fi.isDir() && fi.isWritable();
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────

RecorderWindow::RecorderWindow(ShowRecorder *rec, QWidget *parent)
    : QWidget(parent, Qt::Window)
    , m_rec(rec)
{
    Q_ASSERT(rec);
    const auto &t = Theme::tokens();
    setWindowTitle(tr("Record Show"));
    setObjectName(QStringLiteral("recorderWindow"));
    setMinimumSize(720, 600);
    resize(1000, 780);

    // Local rules for the pieces the app theme has no vocabulary for. IDs
    // outrank the theme's type selectors, :focus included.
    setStyleSheet(QStringLiteral(
        "QFrame#recHeader { background:%1; border:none; }"
        "QLineEdit#recChannelName { background:transparent; border:1px solid transparent; border-radius:3px;"
        "  padding:2px 6px; min-height:20px; font-size:14px; }"
        "QLineEdit#recChannelName:hover { border:1px solid %2; }"
        "QLineEdit#recChannelName:focus { border:1px solid %3; background:%4; padding:2px 6px; }"
        "QLineEdit#recChannelName:read-only { border:1px solid transparent; background:transparent; }"
        "QPushButton#recQuick { padding:3px 10px; min-height:18px; font-size:12px; }"
        "QPushButton#recQuick:focus { padding:2px 9px; }"
        "QSpinBox#recDeskFirst { padding:2px 6px; min-height:18px; font-size:12px; }"
        "QSpinBox#recDeskFirst:focus { padding:1px 5px; }"
        "QPushButton#recMarkerButton { border:1px solid %5; padding:7px 18px; font-size:14px; font-weight:600; }"
        "QPushButton#recMarkerButton:focus { border:2px solid %3; padding:6px 17px; }"
        "QPushButton#recMarkerButton:disabled { border:1px solid %6; }"
        "QTreeWidget#recMarkers { background:%7; border:1px solid %6; border-radius:4px; font-size:14px; }"
        "QTreeWidget#recMarkers::item { padding:4px 6px; }"
        "QScrollArea#recSetupScroll, QScrollArea#recChannelScroll { background:transparent; border:none; }"
        // The setup column is a form to fill in once, not the star: its
        // fields are a size down from the theme's.
        "QWidget#recSetup QLineEdit, QWidget#recSetup QComboBox, QWidget#recSetup QSpinBox,"
        "QWidget#recSetup QPlainTextEdit { padding:4px 8px; min-height:22px; }"
        "QWidget#recSetup QLineEdit:focus, QWidget#recSetup QComboBox:focus, QWidget#recSetup QSpinBox:focus,"
        "QWidget#recSetup QPlainTextEdit:focus { padding:3px 7px; }"
        "QPushButton#recChooseFolder { padding:4px 14px; min-height:22px; }"
        "QPushButton#recChooseFolder:focus { padding:3px 13px; }")
        .arg(t.bgPanel.name(), t.outline.name(), t.outlineFocus.name(), t.bgInteractive.name(),
             t.accent.name(), t.divider.name(), t.bgPanel.name()));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(buildHeader());
    root->addWidget(hairline(this));

    auto *body = new QHBoxLayout();
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    body->addWidget(buildSetup());
    body->addWidget(hairline(this, true));

    auto *split = new QSplitter(Qt::Vertical, this);
    split->setChildrenCollapsible(false);
    split->setHandleWidth(9);
    split->addWidget(buildChannels());
    split->addWidget(buildMarkers());
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    split->setSizes({400, 280});
    body->addWidget(split, 1);
    root->addLayout(body, 1);

    // ── Timers ────────────────────────────────────────────────────────
    m_tick = new QTimer(this);
    m_tick->setInterval(kTickMs);
    connect(m_tick, &QTimer::timeout, this, &RecorderWindow::tick);

    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(400);
    connect(m_saveTimer, &QTimer::timeout, this, &RecorderWindow::saveNow);

    m_monitorTimer = new QTimer(this);
    m_monitorTimer->setSingleShot(true);
    m_monitorTimer->setInterval(250);
    connect(m_monitorTimer, &QTimer::timeout, this, &RecorderWindow::restartMonitoring);

    // ── Engine ────────────────────────────────────────────────────────
    connect(m_rec, &ShowRecorder::stateChanged, this, &RecorderWindow::applyState);
    connect(m_rec, &ShowRecorder::markerAdded, this, &RecorderWindow::appendMarker);
    connect(m_rec, &ShowRecorder::dropout, this, [this](int) { tick(); });
    connect(m_rec, &ShowRecorder::diskLow, this, [this](double secondsLeft) {
        showNotice(Notice::Warn, tr("The drive is nearly full — about %1 of recording left. "
                                    "quewi stops the take cleanly before it runs out.")
                                     .arg(roughDuration(secondsLeft)));
    });
    connect(m_rec, &ShowRecorder::stopped, this, [this](const QString &filePath, const QString &reason) {
        const QString name = QFileInfo(filePath).fileName();
        const bool plain = reason.trimmed().isEmpty();
        showNotice(plain ? Notice::Good : Notice::Warn,
                   plain ? tr("Saved %1").arg(name) : tr("Recording stopped: %1 — saved %2").arg(reason.trimmed(), name),
                   filePath);
    });
    connect(m_rec, &ShowRecorder::errorOccurred, this, [this](const QString &message) {
        showNotice(Notice::Error, message);
    });

    // A console plugged in after the window opened should just appear.
    auto *media = new QMediaDevices(this);
    connect(media, &QMediaDevices::audioInputsChanged, this, [this] {
        if (!m_recording) reloadDevices();
    });

    auto *markerKey = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_M), this);
    markerKey->setContext(Qt::WindowShortcut);
    connect(markerKey, &QShortcut::activated, this, &RecorderWindow::addMarker);

    setSettings(ShowRecorder::loadSettings());
    applyState(m_rec->state());
    for (const Marker &m : m_rec->markers()) appendMarker(m);
}

RecorderWindow::~RecorderWindow() = default;

// ── Header: the button, the clock, the file ──────────────────────────────

QWidget *RecorderWindow::buildHeader()
{
    const auto &t = Theme::tokens();
    auto *header = new QFrame(this);
    header->setObjectName(QStringLiteral("recHeader"));
    auto *lay = new QVBoxLayout(header);
    lay->setContentsMargins(20, 18, 20, 14);
    lay->setSpacing(12);

    auto *top = new QHBoxLayout();
    top->setSpacing(24);

    m_recordButton = new RecorderRecordButton(header);
    m_recordButton->setObjectName(QStringLiteral("recRecordButton"));
    m_recordButton->setText(tr("Record"));
    connect(m_recordButton, &QAbstractButton::clicked, this, &RecorderWindow::toggleRecording);
    top->addWidget(m_recordButton, 0, Qt::AlignVCenter);

    const QString caption = QStringLiteral("color:%1; font-size:11px; font-weight:600; letter-spacing:0.08em;");

    auto *tcBox = new QVBoxLayout();
    tcBox->setSpacing(0);
    auto *tcTop = new QHBoxLayout();
    tcTop->setSpacing(10);
    m_tcCaption = new QLabel(tr("TIMECODE"), header);
    m_tcCaption->setStyleSheet(caption.arg(t.ink60.name()));
    m_tcLock = new QLabel(header);
    m_tcLock->setObjectName(QStringLiteral("recTcLock"));
    tcTop->addWidget(m_tcCaption);
    tcTop->addWidget(m_tcLock);
    tcTop->addStretch(1);
    tcBox->addLayout(tcTop);
    m_tc = new QLabel(QStringLiteral("--:--:--:--"), header);
    m_tc->setObjectName(QStringLiteral("recTimecode"));
    tcBox->addWidget(m_tc);
    top->addLayout(tcBox);

    top->addStretch(1);

    auto *elBox = new QVBoxLayout();
    elBox->setSpacing(0);
    auto *elCaption = new QLabel(tr("ELAPSED"), header);
    elCaption->setStyleSheet(caption.arg(t.ink60.name()));
    elCaption->setAlignment(Qt::AlignRight);
    m_elapsed = new QLabel(QStringLiteral("00:00:00"), header);
    m_elapsed->setObjectName(QStringLiteral("recElapsed"));
    m_elapsed->setAlignment(Qt::AlignRight);
    elBox->addWidget(elCaption);
    elBox->addWidget(m_elapsed);
    top->addLayout(elBox);
    lay->addLayout(top);

    // The file, and what's been written.
    auto *bottom = new QHBoxLayout();
    bottom->setSpacing(16);
    auto *file = new ElideLabel(Qt::ElideMiddle, header);
    file->setObjectName(QStringLiteral("recFileLine"));
    file->setStyleSheet(QStringLiteral("font-size:13px;"));
    m_fileLine = file;
    bottom->addWidget(m_fileLine, 1);
    m_written = new QLabel(header);
    m_written->setObjectName(QStringLiteral("recWritten"));
    m_written->setStyleSheet(QStringLiteral("color:%1; font-size:13px;").arg(t.ink60.name()));
    bottom->addWidget(m_written);
    m_dropouts = new QLabel(header);
    m_dropouts->setObjectName(QStringLiteral("recDropouts"));
    bottom->addWidget(m_dropouts);
    lay->addLayout(bottom);

    // Inline notice — disk low, stopped, an error. Never a popup.
    m_notice = new QFrame(header);
    m_notice->setObjectName(QStringLiteral("recNotice"));
    auto *nl = new QHBoxLayout(m_notice);
    nl->setContentsMargins(12, 8, 8, 8);
    nl->setSpacing(10);
    m_noticeText = new QLabel(m_notice);
    m_noticeText->setObjectName(QStringLiteral("recNoticeText"));
    m_noticeText->setWordWrap(true);
    m_noticeText->setTextInteractionFlags(Qt::TextSelectableByMouse);
    nl->addWidget(m_noticeText, 1);
    m_noticeReveal = new QPushButton(tr("Show in folder"), m_notice);
    m_noticeReveal->setObjectName(QStringLiteral("recQuick"));
    connect(m_noticeReveal, &QPushButton::clicked, this, [this] {
        if (!m_revealPath.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_revealPath).absolutePath()));
    });
    nl->addWidget(m_noticeReveal, 0, Qt::AlignTop);
    auto *dismiss = new QPushButton(tr("Dismiss"), m_notice);
    dismiss->setObjectName(QStringLiteral("recQuick"));
    connect(dismiss, &QPushButton::clicked, this, [this] { showNotice(Notice::None, {}); });
    nl->addWidget(dismiss, 0, Qt::AlignTop);
    m_notice->hide();
    lay->addWidget(m_notice);

    return header;
}

// ── Setup column: input, folder, timecode, details ───────────────────────

QWidget *RecorderWindow::buildSetup()
{
    const auto &t = Theme::tokens();
    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("recSetupScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFixedWidth(kSetupWidth);

    m_setup = new QWidget(scroll);
    m_setup->setObjectName(QStringLiteral("recSetup"));
    auto *lay = new QVBoxLayout(m_setup);
    lay->setContentsMargins(20, 16, 16, 20);
    lay->setSpacing(8);

    // Why everything below is greyed out during a take.
    m_lockNote = new QLabel(tr("Locked while recording — these are fixed for the take."), m_setup);
    m_lockNote->setObjectName(QStringLiteral("recLockNote"));
    m_lockNote->setWordWrap(true);
    m_lockNote->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(t.ink60.name()));
    m_lockNote->setContentsMargins(0, 0, 0, 6);
    m_lockNote->hide();
    lay->addWidget(m_lockNote);

    const auto grid = [this] {
        auto *g = new QGridLayout();
        g->setHorizontalSpacing(12);
        g->setVerticalSpacing(6);
        g->setColumnMinimumWidth(0, 78);
        g->setColumnStretch(1, 1);
        return g;
    };
    const auto changed = [this] { settingsEdited(); };

    // ── Input ─────────────────────────────────────────────────────────
    lay->addWidget(sectionTitle(tr("Input"), m_setup));
    m_device = new QComboBox(m_setup);
    m_device->setObjectName(QStringLiteral("recDevice"));
    m_device->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_device->setMinimumContentsLength(12);
    m_device->setToolTip(tr("The console's USB or Dante audio device"));
    connect(m_device, &QComboBox::currentIndexChanged, this, [this] {
        if (m_loading) return;
        deviceChanged();
        settingsEdited(true);
    });
    lay->addWidget(m_device);

    auto *inRow = new QHBoxLayout();
    inRow->setSpacing(8);
    m_rate = new QComboBox(m_setup);
    m_rate->setObjectName(QStringLiteral("recRate"));
    m_rate->setToolTip(tr("Sample rate — match the console"));
    connect(m_rate, &QComboBox::currentIndexChanged, this, [this] { settingsEdited(true); });
    m_format = new QComboBox(m_setup);
    m_format->setObjectName(QStringLiteral("recFormat"));
    m_format->addItem(tr("24-bit"), int(SampleFormat::Pcm24));
    m_format->addItem(tr("32-bit float"), int(SampleFormat::Float32));
    connect(m_format, &QComboBox::currentIndexChanged, this, changed);
    inRow->addWidget(m_rate, 1);
    inRow->addWidget(m_format, 1);
    lay->addLayout(inRow);

    // ── Save to ───────────────────────────────────────────────────────
    lay->addSpacing(14);
    lay->addWidget(sectionTitle(tr("Save to"), m_setup));
    auto *folderRow = new QHBoxLayout();
    folderRow->setSpacing(8);
    auto *folder = new ElideLabel(Qt::ElideMiddle, m_setup);
    folder->setObjectName(QStringLiteral("recFolder"));
    folder->setStyleSheet(QStringLiteral("font-size:13px;"));
    m_folder = folder;
    m_chooseFolder = new QPushButton(tr("Choose…"), m_setup);
    m_chooseFolder->setObjectName(QStringLiteral("recChooseFolder"));
    connect(m_chooseFolder, &QPushButton::clicked, this, [this] {
        // Start from the folder, or the nearest part of it that still exists.
        QString from = m_folderPath;
        while (!from.isEmpty() && !QFileInfo(from).isDir()) {
            const QString up = QFileInfo(from).absolutePath();
            if (up == from) { from.clear(); break; }
            from = up;
        }
        const QString picked = QFileDialog::getExistingDirectory(this, tr("Save recordings to"), from);
        if (picked.isEmpty()) return;
        m_folderPath = QDir::cleanPath(picked);
        settingsEdited();
    });
    folderRow->addWidget(m_folder, 1);
    folderRow->addWidget(m_chooseFolder);
    lay->addLayout(folderRow);
    m_disk = new QLabel(m_setup);
    m_disk->setObjectName(QStringLiteral("recDisk"));
    m_disk->setWordWrap(true);
    lay->addWidget(m_disk);
    m_folderError = new QLabel(m_setup);
    m_folderError->setObjectName(QStringLiteral("recFolderError"));
    m_folderError->setWordWrap(true);
    m_folderError->setStyleSheet(QStringLiteral("color:%1; font-size:13px; font-weight:600;").arg(t.err.name()));
    m_folderError->hide();
    lay->addWidget(m_folderError);

    // ── Timecode ──────────────────────────────────────────────────────
    lay->addSpacing(14);
    lay->addWidget(sectionTitle(tr("Timecode"), m_setup));
    auto *tc = grid();
    m_tcSource = new QComboBox(m_setup);
    m_tcSource->setObjectName(QStringLiteral("recTcSource"));
    for (TimecodeSource s : {TimecodeSource::TimeOfDay, TimecodeSource::FreeRun, TimecodeSource::Ltc, TimecodeSource::Mtc})
        m_tcSource->addItem(sourceLabel(s), int(s));
    connect(m_tcSource, &QComboBox::currentIndexChanged, this, [this] {
        updateTimecodeFields();
        settingsEdited();
    });
    tc->addWidget(fieldLabel(tr("Source"), m_setup), 0, 0);
    tc->addWidget(m_tcSource, 0, 1);

    m_tcDetailLabel = fieldLabel(QString(), m_setup);
    tc->addWidget(m_tcDetailLabel, 1, 0);
    m_freeRunStart = new QLineEdit(m_setup);
    m_freeRunStart->setObjectName(QStringLiteral("recFreeRunStart"));
    m_freeRunStart->setPlaceholderText(QStringLiteral("01:00:00:00"));
    connect(m_freeRunStart, &QLineEdit::textEdited, this, changed);
    tc->addWidget(m_freeRunStart, 1, 1);
    m_ltcChannel = new QSpinBox(m_setup);
    m_ltcChannel->setObjectName(QStringLiteral("recLtcChannel"));
    m_ltcChannel->setRange(1, 128);
    m_ltcChannel->setPrefix(tr("Ch "));
    connect(m_ltcChannel, &QSpinBox::valueChanged, this, changed);
    tc->addWidget(m_ltcChannel, 1, 1);
    m_mtcPort = new QComboBox(m_setup);
    m_mtcPort->setObjectName(QStringLiteral("recMtcPort"));
    m_mtcPort->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_mtcPort->setMinimumContentsLength(10);
    connect(m_mtcPort, &QComboBox::currentIndexChanged, this, [this] {
        if (m_loading) return;
        m_wantedMtcPort = m_mtcPort->currentData().toString();
        settingsEdited();
    });
    tc->addWidget(m_mtcPort, 1, 1);

    m_tcRate = new QComboBox(m_setup);
    m_tcRate->setObjectName(QStringLiteral("recTcRate"));
    for (Timecode::Rate r : Timecode::allRates())
        m_tcRate->addItem(tr("%1 fps").arg(Timecode::rateLabel(r)), int(r));
    connect(m_tcRate, &QComboBox::currentIndexChanged, this, changed);
    tc->addWidget(fieldLabel(tr("Frame rate"), m_setup), 2, 0);
    tc->addWidget(m_tcRate, 2, 1);
    lay->addLayout(tc);
    m_tcHint = noteLabel(m_setup);
    lay->addWidget(m_tcHint);

    // ── Details (metadata written into the file) ──────────────────────
    lay->addSpacing(14);
    lay->addWidget(sectionTitle(tr("Details"), m_setup));
    auto *info = grid();
    int row = 0;
    const auto line = [&](const QString &label, const char *name, const QString &placeholder) {
        auto *e = new QLineEdit(m_setup);
        e->setObjectName(QLatin1String(name));
        e->setPlaceholderText(placeholder);
        connect(e, &QLineEdit::textEdited, this, changed);
        info->addWidget(fieldLabel(label, m_setup), row, 0);
        info->addWidget(e, row, 1);
        ++row;
        return e;
    };
    m_show        = line(tr("Show"), "recShow", tr("Into the Woods"));
    m_venue       = line(tr("Venue"), "recVenue", QString());
    m_performance = line(tr("Performance"), "recPerformance", tr("Fri eve"));
    m_engineer    = line(tr("Engineer"), "recEngineer", QString());
    m_console     = line(tr("Console"), "recConsole", QString());
    m_notes = new QPlainTextEdit(m_setup);
    m_notes->setObjectName(QStringLiteral("recNotes"));
    m_notes->setFixedHeight(64);
    m_notes->setTabChangesFocus(true);
    connect(m_notes, &QPlainTextEdit::textChanged, this, changed);
    info->addWidget(fieldLabel(tr("Notes"), m_setup), row, 0, Qt::AlignTop);
    info->addWidget(m_notes, row, 1);
    lay->addLayout(info);
    auto *infoNote = noteLabel(m_setup);
    infoNote->setText(tr("Written into the file, so any DAW shows them."));
    lay->addWidget(infoNote);

    lay->addStretch(1);
    scroll->setWidget(m_setup);
    return scroll;
}

// ── Channels ─────────────────────────────────────────────────────────────

QWidget *RecorderWindow::buildChannels()
{
    const auto &t = Theme::tokens();
    auto *panel = new QWidget(this);
    auto *lay = new QVBoxLayout(panel);
    lay->setContentsMargins(20, 16, 12, 6);
    lay->setSpacing(10);

    auto *head = new QHBoxLayout();
    head->setSpacing(8);
    head->addWidget(sectionTitle(tr("Channels"), panel));
    m_channelCount = new QLabel(panel);
    m_channelCount->setObjectName(QStringLiteral("recChannelCount"));
    m_channelCount->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(t.ink40.name()));
    head->addWidget(m_channelCount);
    head->addStretch(1);
    const auto quick = [&](const QString &text, const char *name, const QString &tip) {
        auto *b = new QPushButton(text, panel);
        b->setObjectName(QStringLiteral("recQuick"));
        b->setProperty("recRole", QLatin1String(name));
        b->setToolTip(tip);
        head->addWidget(b);
        return b;
    };
    m_armAll   = quick(tr("All"), "all", tr("Record every channel"));
    m_armNone  = quick(tr("None"), "none", tr("Record no channels"));
    m_armFirst = quick(tr("1–32"), "first32", tr("Record channels 1 to 32 only"));
    connect(m_armAll, &QPushButton::clicked, this, [this] { armOnly(1, int(m_rows.size())); });
    connect(m_armNone, &QPushButton::clicked, this, [this] { armOnly(0, -1); });
    connect(m_armFirst, &QPushButton::clicked, this, [this] { armOnly(1, 32); });
    lay->addLayout(head);

    // Names from the connected console, and where input 1 sits on it.
    auto *desk = new QHBoxLayout();
    desk->setSpacing(8);
    m_deskNames = new QPushButton(tr("Names from desk"), panel);
    m_deskNames->setObjectName(QStringLiteral("recQuick"));
    m_deskNames->setProperty("recRole", QLatin1String("deskNames"));
    connect(m_deskNames, &QPushButton::clicked, this, &RecorderWindow::pullNamesFromDesk);
    desk->addWidget(m_deskNames);
    auto *firstLabel = new QLabel(tr("Input 1 is desk channel"), panel);
    firstLabel->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(t.ink40.name()));
    desk->addWidget(firstLabel);
    m_deskFirst = new QSpinBox(panel);
    m_deskFirst->setObjectName(QStringLiteral("recDeskFirst"));
    m_deskFirst->setRange(1, 512);
    m_deskFirst->setToolTip(tr("If the console's USB / Dante outputs don't start at its channel 1, "
                               "say which desk channel arrives on input 1"));
    firstLabel->setBuddy(m_deskFirst);
    connect(m_deskFirst, &QSpinBox::valueChanged, this, [this] { deskFirstChannelChanged(); });
    desk->addWidget(m_deskFirst);
    desk->addStretch(1);
    lay->addLayout(desk);
    refreshDeskButton();

    m_channelScroll = new QScrollArea(panel);
    m_channelScroll->setObjectName(QStringLiteral("recChannelScroll"));
    m_channelScroll->setWidgetResizable(true);
    m_channelScroll->setFrameShape(QFrame::NoFrame);
    m_channelScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_channelHost = new QWidget(m_channelScroll);
    auto *hostLay = new QVBoxLayout(m_channelHost);
    hostLay->setContentsMargins(0, 0, 10, 0);
    hostLay->setSpacing(0);
    m_channelGrid = new QGridLayout();
    m_channelGrid->setContentsMargins(0, 0, 0, 0);
    m_channelGrid->setHorizontalSpacing(28);
    m_channelGrid->setVerticalSpacing(0);
    hostLay->addLayout(m_channelGrid);
    m_noChannels = new QLabel(tr("No input device yet.\nConnect the console over USB and it shows up under Input."), m_channelHost);
    m_noChannels->setAlignment(Qt::AlignCenter);
    m_noChannels->setStyleSheet(QStringLiteral("color:%1; font-size:14px; padding:36px 0;").arg(t.ink60.name()));
    hostLay->addWidget(m_noChannels);
    hostLay->addStretch(1);
    m_channelScroll->setWidget(m_channelHost);
    m_channelScroll->viewport()->installEventFilter(this);
    lay->addWidget(m_channelScroll, 1);
    return panel;
}

// ── Markers ──────────────────────────────────────────────────────────────

QWidget *RecorderWindow::buildMarkers()
{
    const auto &t = Theme::tokens();
    auto *panel = new QWidget(this);
    auto *lay = new QVBoxLayout(panel);
    lay->setContentsMargins(20, 6, 20, 16);
    lay->setSpacing(10);

    auto *head = new QHBoxLayout();
    head->setSpacing(8);
    head->addWidget(sectionTitle(tr("Markers"), panel));
    m_markerCount = new QLabel(panel);
    m_markerCount->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(t.ink40.name()));
    head->addWidget(m_markerCount);
    head->addStretch(1);
    lay->addLayout(head);

    m_markers = new QTreeWidget(panel);
    m_markers->setObjectName(QStringLiteral("recMarkers"));
    m_markers->setColumnCount(3);
    m_markers->setHeaderLabels({tr("Time"), tr("Timecode"), tr("Marker")});
    m_markers->setRootIsDecorated(false);
    m_markers->setUniformRowHeights(true);
    m_markers->setSelectionMode(QAbstractItemView::NoSelection);
    m_markers->setFocusPolicy(Qt::NoFocus);
    m_markers->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_markers->header()->setStretchLastSection(true);
    m_markers->header()->setSectionsMovable(false);
    m_markers->header()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_markers->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_markers->setColumnWidth(0, 96);
    m_markers->setColumnWidth(1, 128);
    m_markers->setMinimumHeight(84);

    // The empty state sits on the list itself.
    m_markersEmpty = new QLabel(m_markers->viewport());
    m_markersEmpty->setAlignment(Qt::AlignCenter);
    m_markersEmpty->setWordWrap(true);
    m_markersEmpty->setStyleSheet(QStringLiteral("color:%1; font-size:13px; background:transparent;").arg(t.ink40.name()));
    m_markersEmpty->setText(tr("Every GO drops a marker here while you record.\nAdd your own with Marker or Ctrl+M."));
    m_markers->viewport()->installEventFilter(this);
    lay->addWidget(m_markers, 1);

    auto *row = new QHBoxLayout();
    row->setSpacing(8);
    m_markerName = new QLineEdit(panel);
    m_markerName->setObjectName(QStringLiteral("recMarkerName"));
    m_markerName->setPlaceholderText(tr("Name the next marker (optional)"));
    m_markerName->setClearButtonEnabled(true);
    connect(m_markerName, &QLineEdit::returnPressed, this, &RecorderWindow::addMarker);
    m_markerButton = new QPushButton(tr("Marker"), panel);
    m_markerButton->setObjectName(QStringLiteral("recMarkerButton"));
    m_markerButton->setToolTip(tr("Drop a marker at this moment (Ctrl+M)"));
    connect(m_markerButton, &QPushButton::clicked, this, &RecorderWindow::addMarker);
    auto *keyHint = new QLabel(tr("Ctrl+M"), panel);
    keyHint->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(t.ink40.name()));
    row->addWidget(m_markerName, 1);
    row->addWidget(m_markerButton);
    row->addWidget(keyHint);
    lay->addLayout(row);
    return panel;
}

// ── Prefill from the app ─────────────────────────────────────────────────

void RecorderWindow::setMidiPorts(const QStringList &ports)
{
    m_midiPorts = ports;
    const QSignalBlocker block(m_mtcPort);
    m_mtcPort->clear();
    if (ports.isEmpty()) m_mtcPort->addItem(tr("No MIDI inputs"), QString());
    for (const QString &p : ports) m_mtcPort->addItem(p, p);
    // A remembered port that isn't plugged in stays chosen, and says so.
    if (!m_wantedMtcPort.isEmpty() && !ports.contains(m_wantedMtcPort))
        m_mtcPort->addItem(tr("%1 (not connected)").arg(m_wantedMtcPort), m_wantedMtcPort);
    const int at = m_mtcPort->findData(m_wantedMtcPort);
    m_mtcPort->setCurrentIndex(at >= 0 ? at : 0);
    if (m_wantedMtcPort.isEmpty()) m_wantedMtcPort = m_mtcPort->currentData().toString();
    refreshReadiness();
}

void RecorderWindow::setShowName(const QString &name)
{
    if (m_show->text().trimmed().isEmpty() || m_show->text() == m_prefillShow) {
        m_show->setText(name);
        settingsEdited();
    }
    m_prefillShow = name;
}

void RecorderWindow::setConsoleName(const QString &name)
{
    if (m_console->text().trimmed().isEmpty() || m_console->text() == m_prefillConsole) {
        m_console->setText(name);
        settingsEdited();
    }
    m_prefillConsole = name;
}

void RecorderWindow::setChannelNames(const QStringList &names)
{
    if (m_locked) { m_prefillNames = names; return; }
    for (int i = 0; i < m_rows.size(); ++i) {
        QLineEdit *e = m_rows[i].name;
        const QString was = m_prefillNames.value(i);
        if (e->text().trimmed().isEmpty() || e->text() == was) e->setText(names.value(i));
    }
    m_prefillNames = names;
    settingsEdited();
}

// ── Names from the desk ──────────────────────────────────────────────────

namespace {
// Blank, or what an unnamed channel looks like ("Ch 7", "ch07", "CH 7").
bool looksUnnamed(const QString &text, int channel)
{
    const QString t = text.trimmed();
    if (t.isEmpty()) return true;
    static const QRegularExpression re(QStringLiteral("^ch\\s*0*(\\d+)$"),
                                       QRegularExpression::CaseInsensitiveOption);
    const auto m = re.match(t);
    return m.hasMatch() && m.captured(1).toInt() == channel;
}
} // namespace

void RecorderWindow::setDeskAvailable(bool available, const QString &deskName)
{
    const bool was = m_deskAvailable;
    const bool otherDesk = available && was && deskName != m_deskName;
    m_deskAvailable = available;
    m_deskName = deskName;
    if (!available || otherDesk) {
        // What the last desk said is no longer what's plugged in.
        m_deskCache.clear();
        m_deskForce.clear();
    }
    refreshDeskButton();
    // Just connected: ask for every row, and fill only what nobody has named.
    if (available && (!was || otherDesk) && !m_rows.isEmpty())
        emit namesFromDeskRequested(deskFirstChannel(), int(m_rows.size()));
}

int RecorderWindow::deskFirstChannel() const
{
    return m_deskFirst ? m_deskFirst->value() : 1;
}

void RecorderWindow::setDeskFirstChannel(int channel)
{
    m_deskFirst->setValue(channel);
}

void RecorderWindow::refreshDeskButton()
{
    if (!m_deskNames) return;
    const bool can = m_deskAvailable && !m_locked && !m_rows.isEmpty();
    m_deskNames->setEnabled(can);
    m_deskFirst->setEnabled(!m_locked);
    const QString desk = m_deskName.isEmpty() ? tr("the console") : m_deskName;
    if (!m_deskAvailable)
        m_deskNames->setToolTip(tr("Connect the console in quewi Mix to read its channel names"));
    else
        m_deskNames->setToolTip(tr("Read the channel names from %1 — replaces names typed here").arg(desk));
}

void RecorderWindow::pullNamesFromDesk()
{
    if (!m_deskAvailable || m_locked || m_rows.isEmpty()) return;
    // The engineer asked: the desk's names win over what's typed — but only
    // for the answers to this request.
    m_deskForce.clear();
    for (int i = 0; i < m_rows.size(); ++i) m_deskForce.insert(i);
    m_deskForceAge.start();
    emit namesFromDeskRequested(deskFirstChannel(), int(m_rows.size()));
}

void RecorderWindow::applyDeskChannelName(int deskChannel, const QString &name)
{
    if (deskChannel < 1) return;
    m_deskCache.insert(deskChannel, name);
    const int row = deskChannel - deskFirstChannel();
    if (row < 0 || row >= m_rows.size()) return;
    if (applyDeskNameToRow(row, name)) settingsEdited();
}

void RecorderWindow::applyDeskNames()
{
    bool changed = false;
    const int first = deskFirstChannel();
    for (int i = 0; i < m_rows.size(); ++i) {
        const auto it = m_deskCache.constFind(first + i);
        if (it != m_deskCache.constEnd()) changed |= applyDeskNameToRow(i, *it);
    }
    if (changed) settingsEdited();
}

bool RecorderWindow::applyDeskNameToRow(int row, const QString &name)
{
    // Mid-recording the names are part of the take; leave them be.
    if (m_locked || row < 0 || row >= m_rows.size()) return false;
    while (m_deskFilled.size() < m_rows.size()) m_deskFilled << QString();

    QLineEdit *e = m_rows[row].name;
    const QString now = e->text().trimmed();
    const QString ours = m_deskFilled[row];
    const QString want = name.trimmed();
    // A pull's licence to overwrite lasts as long as its answers take to
    // arrive — not forever, or a rename hours later would undo typing.
    const bool forced = m_deskForce.remove(row) && m_deskForceAge.isValid()
                     && m_deskForceAge.elapsed() < kDeskForceMs;

    // An empty desk name never blanks a name — unless it's one the desk gave
    // us and has now taken back.
    if (want.isEmpty()) {
        if (!ours.isEmpty() && now == ours) {
            e->setText(QString());
            m_deskFilled[row].clear();
            return true;
        }
        return false;
    }

    const bool replaceable = forced || looksUnnamed(now, row + 1) || (!ours.isEmpty() && now == ours);
    if (!replaceable) return false;
    m_deskFilled[row] = want;
    if (now == want) return false;
    e->setText(want);
    return true;
}

void RecorderWindow::deskFirstChannelChanged()
{
    // Names the desk put in belong to the old mapping: take them out, put in
    // what's known for the new one, and ask for the rest.
    bool changed = false;
    for (int i = 0; i < m_rows.size() && i < m_deskFilled.size(); ++i) {
        if (!m_deskFilled[i].isEmpty() && m_rows[i].name->text().trimmed() == m_deskFilled[i]) {
            m_rows[i].name->setText(QString());
            changed = true;
        }
        m_deskFilled[i].clear();
    }
    m_deskForce.clear();
    applyDeskNames();
    if (changed) settingsEdited();
    if (m_deskAvailable && !m_rows.isEmpty())
        emit namesFromDeskRequested(deskFirstChannel(), int(m_rows.size()));
}

// ── Settings ⇄ fields ────────────────────────────────────────────────────

RecorderSettings RecorderWindow::settings() const
{
    RecorderSettings s;
    if (const InputDevice *d = currentDevice()) s.deviceId = d->id;
    s.sampleRate = m_rate->currentData().isValid() ? m_rate->currentData().toInt() : 48000;
    s.channels = armedChannels();
    for (int ch : std::as_const(s.channels)) s.channelNames << m_rows[ch - 1].name->text().trimmed();
    s.format = SampleFormat(m_format->currentData().toInt());
    s.folder = m_folderPath;
    s.tcSource = TimecodeSource(m_tcSource->currentData().toInt());
    s.tcRate = Timecode::Rate(m_tcRate->currentData().toInt());
    s.freeRunStart = m_freeRunStart->text().trimmed();
    if (s.freeRunStart.isEmpty()) s.freeRunStart = QStringLiteral("01:00:00:00");
    s.ltcChannel = m_ltcChannel->value();
    s.mtcPort = m_wantedMtcPort;
    s.info.show = m_show->text().trimmed();
    s.info.venue = m_venue->text().trimmed();
    s.info.performance = m_performance->text().trimmed();
    s.info.engineer = m_engineer->text().trimmed();
    s.info.console = m_console->text().trimmed();
    s.info.notes = m_notes->toPlainText().trimmed();
    return s;
}

void RecorderWindow::setSettings(const RecorderSettings &s)
{
    m_loading = true;

    m_folderPath = s.folder.isEmpty() ? ShowRecorder::defaultFolder() : QDir::cleanPath(s.folder);
    m_format->setCurrentIndex(qMax(0, m_format->findData(int(s.format))));
    m_tcSource->setCurrentIndex(qMax(0, m_tcSource->findData(int(s.tcSource))));
    m_tcRate->setCurrentIndex(qMax(0, m_tcRate->findData(int(s.tcRate))));
    m_freeRunStart->setText(s.freeRunStart);
    m_ltcChannel->setValue(qMax(1, s.ltcChannel));
    m_wantedMtcPort = s.mtcPort;
    m_show->setText(s.info.show.isEmpty() ? m_prefillShow : s.info.show);
    m_venue->setText(s.info.venue);
    m_performance->setText(s.info.performance);
    m_engineer->setText(s.info.engineer);
    m_console->setText(s.info.console.isEmpty() ? m_prefillConsole : s.info.console);
    m_notes->setPlainText(s.info.notes);

    // What was armed and named on this device. channels empty = all of them.
    if (!s.deviceId.isEmpty() || !s.channels.isEmpty()) {
        DeviceMemory mem;
        int top = 0;
        for (int ch : s.channels) top = qMax(top, ch);
        mem.armed.fill(false, top);
        mem.names.resize(top);
        for (int i = 0; i < s.channels.size(); ++i) {
            const int ch = s.channels[i];
            if (ch < 1) continue;
            mem.armed[ch - 1] = true;
            mem.names[ch - 1] = s.channelNames.value(i);
        }
        if (s.channels.isEmpty()) mem.names = s.channelNames;   // "all": names run 1, 2, 3 …
        m_memory.insert(s.deviceId, mem);
    }

    // The device: the remembered one; failing that the one with the most
    // channels — that's the console, not the laptop's microphone.
    m_shownDevice = s.deviceId;
    if (!m_rows.isEmpty()) rebuildChannelRows(0);
    m_loading = false;
    reloadDevices();
    m_loading = true;

    const int rate = m_rate->findData(s.sampleRate);
    if (rate >= 0) m_rate->setCurrentIndex(rate);
    setMidiPorts(m_midiPorts);
    m_loading = false;

    updateTimecodeFields();
    refreshReadiness();
    if (isVisible()) m_monitorTimer->start();
}

void RecorderWindow::setDevices(const QVector<InputDevice> &devices)
{
    m_deviceOverride = devices;
    reloadDevices();
}

void RecorderWindow::reloadDevices()
{
    m_devices = m_deviceOverride.isEmpty() ? ShowRecorder::inputDevices() : m_deviceOverride;

    const QByteArray wanted = m_shownDevice;
    int pick = -1, most = -1;
    {
        const QSignalBlocker block(m_device);
        m_device->clear();
        for (int i = 0; i < m_devices.size(); ++i) {
            const InputDevice &d = m_devices[i];
            m_device->addItem(tr("%1  ·  %2 ch").arg(d.name).arg(d.maxChannels), d.id);
            if (d.id == wanted) pick = i;
            if (most < 0 || d.maxChannels > m_devices[most].maxChannels) most = i;
        }
        if (m_devices.isEmpty()) m_device->addItem(tr("No input devices found"));
        m_device->setEnabled(!m_devices.isEmpty() && !m_locked);
        m_device->setCurrentIndex(pick >= 0 ? pick : qMax(0, most));
    }
    // Same device as before: leave the rows (and what's typed in them) alone.
    const InputDevice *now = currentDevice();
    if (!now || now->id != wanted || m_rows.size() != now->maxChannels || pick < 0) deviceChanged();
    refreshReadiness();
    if (isVisible()) m_monitorTimer->start();
}

const InputDevice *RecorderWindow::currentDevice() const
{
    const int i = m_device->currentIndex();
    return (i >= 0 && i < m_devices.size()) ? &m_devices[i] : nullptr;
}

void RecorderWindow::rememberDevice()
{
    if (m_rows.isEmpty()) return;
    DeviceMemory mem;
    for (const ChannelRow &r : std::as_const(m_rows)) {
        mem.armed << r.arm->isChecked();
        mem.names << r.name->text();
    }
    m_memory.insert(m_shownDevice, mem);
}

void RecorderWindow::deviceChanged()
{
    const bool wasLoading = m_loading;
    m_loading = true;
    rememberDevice();

    const InputDevice *d = currentDevice();
    m_shownDevice = d ? d->id : QByteArray();
    rebuildChannelRows(d ? d->maxChannels : 0);

    // Rates this device offers, keeping the one in use when it can.
    const int before = m_rate->currentData().isValid() ? m_rate->currentData().toInt() : 0;
    {
        const QSignalBlocker block(m_rate);
        m_rate->clear();
        if (d) {
            QVector<int> rates = d->sampleRates;
            if (rates.isEmpty()) rates << d->preferredRate;
            for (int hz : std::as_const(rates)) m_rate->addItem(rateText(hz), hz);
            int at = m_rate->findData(before);
            if (at < 0) at = m_rate->findData(d->preferredRate);
            m_rate->setCurrentIndex(qMax(0, at));
        }
        m_rate->setEnabled(d && !m_locked);
    }
    m_ltcChannel->setMaximum(d ? qMax(1, d->maxChannels) : 128);

    if (d) {
        const auto mem = m_memory.constFind(d->id);
        for (int i = 0; i < m_rows.size(); ++i) {
            bool armed = true;
            QString name = m_prefillNames.value(i);
            if (mem != m_memory.constEnd()) {
                if (!mem->armed.isEmpty()) armed = mem->armed.value(i, false);
                if (!mem->names.value(i).isEmpty()) name = mem->names.value(i);
            }
            m_rows[i].arm->setChecked(armed);
            m_rows[i].name->setText(name);
        }
    }
    applyDeskNames();     // what the desk has said fills this device's blanks too
    updateChannelCount();
    m_loading = wasLoading;
}

void RecorderWindow::rebuildChannelRows(int count)
{
    for (const ChannelRow &r : std::as_const(m_rows)) {
        m_channelGrid->removeWidget(r.row);
        delete r.row;
    }
    m_rows.clear();
    m_deskFilled.clear();
    m_deskForce.clear();
    m_gridColumns = 0;

    for (int i = 0; i < count; ++i) {
        ChannelRow r;
        r.row = new QWidget(m_channelHost);
        r.row->setFixedHeight(kChannelRowHeight);
        auto *h = new QHBoxLayout(r.row);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(8);
        r.arm = new RecorderArmButton(i + 1, r.row);
        r.arm->setObjectName(QStringLiteral("recArm%1").arg(i + 1));
        r.name = new QLineEdit(r.row);
        r.name->setObjectName(QStringLiteral("recChannelName"));
        r.name->setPlaceholderText(tr("Ch %1").arg(i + 1));
        r.name->setMaxLength(64);
        r.meter = new RecorderMeter(r.row);
        h->addWidget(r.arm);
        h->addWidget(r.name, 5);
        h->addWidget(r.meter, 4);
        connect(r.arm, &QAbstractButton::toggled, this, [this] {
            if (m_loading) return;
            updateChannelCount();
            settingsEdited();
        });
        connect(r.name, &QLineEdit::textEdited, this, [this] { settingsEdited(); });
        // Enter walks down the list, so 32 names are 32 Enters.
        connect(r.name, &QLineEdit::returnPressed, this, [this, i] {
            if (i + 1 >= m_rows.size()) return;
            m_rows[i + 1].name->setFocus(Qt::TabFocusReason);
            m_rows[i + 1].name->selectAll();
            m_channelScroll->ensureWidgetVisible(m_rows[i + 1].row, 0, kChannelRowHeight);
        });
        m_rows << r;
    }
    m_noChannels->setVisible(count == 0);
    m_armFirst->setVisible(count > 32);
    m_armAll->setEnabled(count > 0 && !m_locked);
    m_armNone->setEnabled(count > 0 && !m_locked);
    refreshDeskButton();
    reflowChannels();
}

// Channels read left to right, like the console's strips: one column when
// it's narrow, more as the window grows.
void RecorderWindow::reflowChannels()
{
    const int n = int(m_rows.size());
    if (n == 0) return;
    const int width = m_channelScroll->viewport()->width() - 10;
    const int gap = m_channelGrid->horizontalSpacing();
    const int columns = qBound(1, (width + gap) / (kChannelColumnMin + gap), 4);
    if (columns == m_gridColumns) return;
    for (int c = 0; c < qMax(columns, m_gridColumns); ++c) m_channelGrid->setColumnStretch(c, c < columns ? 1 : 0);
    m_gridColumns = columns;
    for (int i = 0; i < n; ++i) {
        m_channelGrid->removeWidget(m_rows[i].row);
        m_channelGrid->addWidget(m_rows[i].row, i / columns, i % columns);
    }
}

void RecorderWindow::armOnly(int first, int last)
{
    m_loading = true;
    for (int i = 0; i < m_rows.size(); ++i) m_rows[i].arm->setChecked(i + 1 >= first && i + 1 <= last);
    m_loading = false;
    updateChannelCount();
    settingsEdited();
}

QVector<int> RecorderWindow::armedChannels() const
{
    QVector<int> out;
    for (int i = 0; i < m_rows.size(); ++i)
        if (m_rows[i].arm->isChecked()) out << i + 1;
    return out;
}

void RecorderWindow::updateChannelCount()
{
    const int n = int(m_rows.size());
    if (n == 0) { m_channelCount->clear(); return; }
    const int armed = int(armedChannels().size());
    m_channelCount->setText(armed == n ? tr("all %1 armed").arg(n) : tr("%1 of %2 armed").arg(armed).arg(n));
}

void RecorderWindow::updateTimecodeFields()
{
    const auto src = TimecodeSource(m_tcSource->currentData().toInt());
    m_freeRunStart->setVisible(src == TimecodeSource::FreeRun);
    m_ltcChannel->setVisible(src == TimecodeSource::Ltc);
    m_mtcPort->setVisible(src == TimecodeSource::Mtc);
    m_tcDetailLabel->setVisible(src != TimecodeSource::TimeOfDay);
    switch (src) {
    case TimecodeSource::TimeOfDay:
        m_tcHint->setText(tr("The file is stamped with the clock time of its first sample."));
        break;
    case TimecodeSource::FreeRun:
        m_tcDetailLabel->setText(tr("Starts at"));
        m_tcHint->setText(tr("Counts up from the start you set, every take."));
        break;
    case TimecodeSource::Ltc:
        m_tcDetailLabel->setText(tr("On input"));
        m_tcHint->setText(tr("Reads LTC from that input — arm it so it's recorded. "
                             "If there's no signal when you press Record, the take uses time of day."));
        break;
    case TimecodeSource::Mtc:
        m_tcDetailLabel->setText(tr("MIDI port"));
        m_tcHint->setText(tr("Reads MIDI timecode from that port. "
                             "If nothing is arriving when you press Record, the take uses time of day."));
        break;
    }
}

// ── Readiness: can it record, where to, for how long ─────────────────────

QString RecorderWindow::whyNot() const { return m_whyNot; }

void RecorderWindow::settingsEdited(bool restartMonitor)
{
    if (m_loading) return;
    if (m_remember) m_saveTimer->start();
    refreshReadiness();
    if (restartMonitor && isVisible()) m_monitorTimer->start();
}

void RecorderWindow::saveNow()
{
    m_saveTimer->stop();
    if (m_remember && !m_loading) ShowRecorder::saveSettings(settings());
}

void RecorderWindow::refreshReadiness()
{
    if (m_loading || !m_folder) return;
    const auto &t = Theme::tokens();
    const RecorderSettings s = settings();

    m_folder->setText(QDir::toNativeSeparators(m_folderPath));
    m_folder->setToolTip(QDir::toNativeSeparators(m_folderPath));

    // The window's own reasons first — the ones the engine can't see.
    QString why;
    qint64 frames = 0;
    if (!currentDevice())
        why = tr("No input device. Connect the console and pick it under Input.");
    else if (s.channels.isEmpty())
        why = tr("No channels are armed. Arm at least one to record.");
    else if (s.tcSource == TimecodeSource::FreeRun && !Timecode::parse(s.freeRunStart, s.tcRate, &frames))
        why = tr("The free-run start isn't a timecode. Write it as HH:MM:SS:FF.");
    else
        why = m_rec->whyNot(s);
    m_whyNot = why;

    const bool folderBad = !folderUsable(m_folderPath);
    const QString folderWhy = folderBad ? m_rec->whyNot(s) : QString();
    m_folderError->setText(folderWhy);
    m_folderError->setVisible(folderBad && !folderWhy.isEmpty());
    static_cast<ElideLabel *>(m_folder)->setInk(folderBad ? t.err : t.ink100);

    if (!m_recording) {
        const bool idle = m_rec->state() == ShowRecorder::State::Idle || m_rec->state() == ShowRecorder::State::Failed;
        m_recordButton->setEnabled(idle && why.isEmpty());
        m_recordButton->setToolTip(why);
        auto *file = static_cast<ElideLabel *>(m_fileLine);
        if (why.isEmpty()) {
            const QString next = ShowRecorder::nextFilePath(s);
            file->setText(tr("Next file:  %1").arg(QFileInfo(next).fileName()));
            file->setToolTip(QDir::toNativeSeparators(next));
            file->setInk(t.ink60);
            file->setStyleSheet(QStringLiteral("font-size:13px;"));
        } else {
            file->setText(why);
            file->setToolTip(why);
            file->setInk(t.err);
            file->setStyleSheet(QStringLiteral("font-size:14px; font-weight:600;"));
        }
    }
    refreshDisk();
}

void RecorderWindow::refreshDisk()
{
    const auto &t = Theme::tokens();
    const qint64 free = folderUsable(m_folderPath) ? ShowRecorder::freeBytes(m_folderPath) : -1;
    if (free < 0) { m_disk->hide(); return; }
    const RecorderSettings s = settings();
    const int ch = int(s.channels.size());
    QString text = tr("%1 free").arg(dataSize(free));
    QColor ink = t.ink60;
    if (ch > 0) {
        const double left = ShowRecorder::secondsLeft(s);
        text += tr("  ·  about %1 at %2 ch").arg(roughDuration(left)).arg(ch);
        if (left < kLowDiskSeconds) ink = left < 120 ? t.err : t.warn;
    }
    m_disk->setText(text);
    m_disk->setStyleSheet(QStringLiteral("color:%1; font-size:13px;%2").arg(ink.name(),
        ink == t.ink60 ? QString() : QStringLiteral(" font-weight:600;")));
    m_disk->show();
}

// ── Metering ─────────────────────────────────────────────────────────────

void RecorderWindow::restartMonitoring()
{
    if (!isVisible() || m_rec->state() != ShowRecorder::State::Idle) {
        if (!isVisible() && m_rec->isMonitoring() && !m_recording) m_rec->stopMonitoring();
        return;
    }
    if (m_rec->isMonitoring()) m_rec->stopMonitoring();
    for (const ChannelRow &r : std::as_const(m_rows)) r.meter->reset();
    if (!currentDevice()) return;
    // Meter every channel of the device, armed or not, so a channel can be
    // checked before it's armed.
    RecorderSettings s = settings();
    s.channels.clear();
    s.channelNames.clear();
    // A refusal must show here, not leave silent meters: macOS waiting on (or
    // having refused) microphone access, a device that won't open. Denied and
    // open failures also arrive via errorOccurred; "waiting for the macOS
    // prompt" has no signal, so this is the only place it would surface.
    if (!m_rec->startMonitoring(s) && !m_rec->lastError().isEmpty())
        showNotice(Notice::Warn, m_rec->lastError());
}

void RecorderWindow::tick()
{
    const auto &t = Theme::tokens();
    ++m_ticks;

    // Levels: while monitoring they run 1, 2, 3 … over the device; while
    // recording they're the take's channels in file order.
    const QVector<float> levels = (m_recording || m_rec->isMonitoring()) ? m_rec->levels() : QVector<float>();
    if (m_recording) {
        for (int i = 0; i < m_rolling.size() && i < levels.size(); ++i) {
            const int ch = m_rolling[i];
            if (ch >= 1 && ch <= m_rows.size()) m_rows[ch - 1].meter->setLevel(levels[i]);
        }
    } else {
        for (int i = 0; i < m_rows.size(); ++i) m_rows[i].meter->setLevel(i < levels.size() ? levels[i] : 0.f);
    }
    checkForSilence(levels);

    // Live timecode while monitoring too (dim until Record), so the operator
    // can see LTC / MTC arriving before the take starts.
    if (m_recording || m_rec->isMonitoring()) {
        const QString tc = m_rec->currentTimecode();
        if (!tc.isEmpty() && tc != m_tc->text()) m_tc->setText(tc);
    }
    if (m_recording) {
        const QString el = clock(m_rec->elapsedSeconds());
        if (el != m_elapsed->text()) m_elapsed->setText(el);
        const QString written = tr("%1 written").arg(dataSize(m_rec->bytesWritten()));
        if (written != m_written->text()) m_written->setText(written);

        const int drops = m_rec->dropouts();
        const QString d = drops == 0 ? tr("No dropouts") : (drops == 1 ? tr("1 dropout") : tr("%1 dropouts").arg(drops));
        if (d != m_dropouts->text()) {
            m_dropouts->setText(d);
            m_dropouts->setStyleSheet(QStringLiteral("color:%1; font-size:13px;%2").arg(
                (drops ? t.warn : t.ink60).name(), drops ? QStringLiteral(" font-weight:700;") : QString()));
        }

        const auto src = TimecodeSource(m_tcSource->currentData().toInt());
        const bool external = src == TimecodeSource::Ltc || src == TimecodeSource::Mtc;
        QString lock;
        QColor ink = t.ink60;
        if (!external) lock = sourceLabel(src);
        else if (m_rec->timecodeLocked()) { lock = tr("● %1 locked").arg(sourceLabel(src)); ink = t.running; }
        else { lock = tr("● No %1 — using time of day").arg(sourceLabel(src)); ink = t.warn; }
        if (lock != m_tcLock->text()) {
            m_tcLock->setText(lock);
            m_tcLock->setStyleSheet(QStringLiteral("color:%1; font-size:11px; font-weight:600;").arg(ink.name()));
        }
    }

    // Once a second: the drive (unplugged? filling up?) and, when idle,
    // whether it could record at all.
    if (m_ticks % 30 == 0) {
        if (m_recording) refreshDisk();
        else if (m_ticks % 60 == 0) refreshReadiness();
    }
}

// ── Recording ────────────────────────────────────────────────────────────

void RecorderWindow::toggleRecording()
{
    if (m_recording) stopRecording(true);
    else startRecording();
}

void RecorderWindow::startRecording()
{
    if (m_rec->state() != ShowRecorder::State::Idle && m_rec->state() != ShowRecorder::State::Failed) return;
    refreshReadiness();
    if (!m_whyNot.isEmpty()) return;
    saveNow();
    showNotice(Notice::None, {});
    const RecorderSettings s = settings();
    m_rolling = s.channels;
    // The meters hand over to the take.
    if (m_rec->isMonitoring()) m_rec->stopMonitoring();
    if (!m_rec->start(s)) {
        showNotice(Notice::Error, m_rec->lastError().isEmpty() ? tr("The recording couldn't start.") : m_rec->lastError());
        applyState(m_rec->state());
        m_monitorTimer->start();
    }
}

void RecorderWindow::stopRecording(bool confirm)
{
    if (!m_recording) return;
    if (confirm) {
        QMessageBox box(QMessageBox::Question, tr("Stop recording?"),
                        tr("Stop recording?"), QMessageBox::NoButton, this);
        box.setInformativeText(tr("The take is finished and saved. A new recording starts a new file."));
        QPushButton *stop = box.addButton(tr("Stop"), QMessageBox::DestructiveRole);
        QPushButton *keep = box.addButton(tr("Keep recording"), QMessageBox::RejectRole);
        box.setDefaultButton(keep);
        box.setEscapeButton(keep);
        box.exec();
        if (box.clickedButton() != stop || !m_recording) return;
    }
    m_rec->stop();
}

void RecorderWindow::addMarker()
{
    if (!m_recording) return;
    QString name = m_markerName->text().trimmed();
    ++m_manualMarkers;
    if (name.isEmpty()) name = tr("Marker %1").arg(m_manualMarkers);
    m_rec->addMarker(QStringLiteral("manual"), name);
    m_markerName->clear();
}

void RecorderWindow::appendMarker(const Marker &m)
{
    const auto &t = Theme::tokens();
    auto *item = new QTreeWidgetItem(m_markers);
    item->setText(0, clock(m.seconds));
    item->setText(1, m.timecode);
    QString name = m.name;
    if (name.isEmpty()) name = m.cueNumber.isEmpty() ? m.kind : tr("Q %1").arg(m.cueNumber);
    if (!m.who.isEmpty()) name += tr("   — %1").arg(m.who);
    item->setText(2, name);
    item->setToolTip(2, m.cueList.isEmpty() ? name : tr("%1 (%2)").arg(name, m.cueList));

    QFont mono = m_markers->font();
    mono.setFamilies({QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
                      QStringLiteral("SF Mono"), QStringLiteral("Menlo"), QStringLiteral("DejaVu Sans Mono")});
    mono.setStyleHint(QFont::Monospace);
    item->setFont(0, mono);
    item->setFont(1, mono);
    item->setForeground(0, t.ink60);
    item->setForeground(1, t.ink60);
    QColor ink = t.ink100;
    if (m.kind == QLatin1String("manual") || m.kind == QLatin1String("note")) ink = t.accentHover;
    else if (m.kind == QLatin1String("dropout") || m.kind == QLatin1String("tc")) ink = t.warn;
    else if (m.kind == QLatin1String("panic") || m.kind == QLatin1String("stop") || m.kind == QLatin1String("fadeAll")) ink = t.err;
    item->setForeground(2, ink);

    m_markersEmpty->hide();
    m_markerCount->setText(QString::number(m_markers->topLevelItemCount()));
    m_markers->scrollToItem(item);
}

void RecorderWindow::applyState(ShowRecorder::State state)
{
    const auto &t = Theme::tokens();
    using State = ShowRecorder::State;
    const bool recording = state == State::Recording;
    const bool busy = state == State::Arming || state == State::Stopping;
    const bool starting = (state == State::Arming || recording) && !m_recording && !m_locked;

    if (starting) {
        // A new take: yesterday's markers and clip lights go.
        m_markers->clear();
        m_markerCount->clear();
        m_markersEmpty->show();
        m_manualMarkers = 0;
        m_elapsed->setText(QStringLiteral("00:00:00"));
        m_written->clear();
        m_dropouts->clear();
        for (const ChannelRow &r : std::as_const(m_rows)) r.meter->reset();
        // Started from somewhere else (OSC, a hotkey)? Then the take has
        // what's armed here, as far as this window can tell.
        if (m_rolling.isEmpty()) m_rolling = armedChannels();
    }

    setControlsLocked(recording || busy);

    switch (state) {
    case State::Arming:
        m_recordButton->setMode(RecorderRecordButton::Mode::Busy);
        m_recordButton->setText(tr("Starting…"));
        break;
    case State::Recording:
        m_recordButton->setMode(RecorderRecordButton::Mode::Rolling);
        m_recordButton->setText(tr("Stop"));
        m_recordButton->setEnabled(true);
        m_recordButton->setToolTip(tr("Stop and save the take"));
        break;
    case State::Stopping:
        m_recordButton->setMode(RecorderRecordButton::Mode::Busy);
        m_recordButton->setText(tr("Saving…"));
        break;
    case State::Idle:
    case State::Failed:
        m_recordButton->setMode(RecorderRecordButton::Mode::Ready);
        m_recordButton->setText(tr("Record"));
        break;
    }

    // The clock: bright while it's counting, quiet when it isn't.
    const QString big = QStringLiteral("color:%1; font-family:%2; font-size:%3px; font-weight:500;");
    m_tc->setStyleSheet(big.arg((recording ? t.ink100 : t.ink40).name(), kMono).arg(40));
    m_elapsed->setStyleSheet(big.arg((recording ? t.ink100 : t.ink40).name(), kMono).arg(28));
    m_markerButton->setEnabled(recording);
    m_markerName->setEnabled(recording || !busy);

    const bool changed = recording != m_recording;
    m_recording = recording;
    for (int i = 0; i < m_rows.size(); ++i) {
        const bool inTake = m_rolling.contains(i + 1);
        m_rows[i].arm->setRolling(recording && inTake);
        m_rows[i].meter->setLive(!recording || inTake);
    }

    if (recording) {
        auto *file = static_cast<ElideLabel *>(m_fileLine);
        file->setText(tr("Recording to:  %1").arg(QFileInfo(m_rec->filePath()).fileName()));
        file->setToolTip(QDir::toNativeSeparators(m_rec->filePath()));
        file->setInk(t.ink100);
        file->setStyleSheet(QStringLiteral("font-size:13px;"));
        tick();
    } else if (!busy) {
        m_rolling.clear();
        m_tc->setText(QStringLiteral("--:--:--:--"));
        if (state == State::Failed && !m_rec->lastError().isEmpty()) showNotice(Notice::Error, m_rec->lastError());
        const auto src = TimecodeSource(m_tcSource->currentData().toInt());
        m_tcLock->setText(sourceLabel(src));
        m_tcLock->setStyleSheet(QStringLiteral("color:%1; font-size:11px; font-weight:600;").arg(t.ink40.name()));
        refreshReadiness();
        if (isVisible()) m_monitorTimer->start();
    }
    if (changed) emit recordingStateChanged(recording);
}

void RecorderWindow::setControlsLocked(bool locked)
{
    m_locked = locked;
    m_setup->setEnabled(!locked);
    m_lockNote->setVisible(locked);
    m_device->setEnabled(!locked && !m_devices.isEmpty());
    for (const ChannelRow &r : std::as_const(m_rows)) {
        r.arm->setEnabled(!locked);
        // Read-only, not disabled: the names must stay readable next to
        // their meters all show long.
        r.name->setReadOnly(locked);
    }
    m_armAll->setEnabled(!locked && !m_rows.isEmpty());
    m_armNone->setEnabled(!locked && !m_rows.isEmpty());
    m_armFirst->setEnabled(!locked);
    refreshDeskButton();
}

QString RecorderWindow::noSignalText()
{
    return tr("No signal on any channel. Check the desk is sending to USB/Dante (its output patch), "
              "and on a Mac that quewi is allowed under System Settings > Privacy & Security > Microphone.");
}

// Every channel that matters at digital silence for a few seconds is almost
// never a quiet stage — it's a desk not patched to its USB/Dante outputs, or
// macOS handing quewi zeros because microphone access is off. Say so, in the
// window, and take it back the moment anything arrives. Some channels silent
// is normal (spare inputs) and says nothing.
void RecorderWindow::checkForSilence(const QVector<float> &levels)
{
    const bool metering = (m_recording || m_rec->isMonitoring()) && !levels.isEmpty();
    if (!metering) {
        m_silentFor.invalidate();
        if (m_silenceShown) { m_silenceShown = false; if (m_noticeText->text() == noSignalText()) showNotice(Notice::None, {}); }
        return;
    }

    // Which levels count: the take's channels while recording; the armed
    // ones while monitoring (all of them when nothing's armed yet).
    bool signal = false;
    const auto loud = [](float v) { return v > kSilenceFloor; };
    if (m_recording) {
        for (float v : levels) signal |= loud(v);
    } else {
        const QVector<int> armed = armedChannels();
        if (armed.isEmpty()) {
            for (float v : levels) signal |= loud(v);
        } else {
            for (int ch : armed) signal |= (ch - 1 < levels.size() && loud(levels[ch - 1]));
        }
    }

    if (signal) {
        m_silentFor.invalidate();
        if (m_silenceShown) {
            m_silenceShown = false;
            if (m_noticeText->text() == noSignalText()) showNotice(Notice::None, {});
        }
        return;
    }
    if (!m_silentFor.isValid()) m_silentFor.start();
    if (!m_silenceShown && m_silentFor.elapsed() >= kSilenceNoticeMs) {
        // Don't paper over something more important (a failure, the drive).
        if (m_notice->isVisible() && m_noticeText->text() != noSignalText()) return;
        m_silenceShown = true;
        showNotice(Notice::Warn, noSignalText());
    }
}

void RecorderWindow::showNotice(Notice kind, const QString &text, const QString &revealPath)
{
    const auto &t = Theme::tokens();
    if (kind == Notice::None || text.isEmpty()) { m_notice->hide(); return; }
    QColor edge = t.loaded;
    if (kind == Notice::Good) edge = t.running;
    else if (kind == Notice::Warn) edge = t.warn;
    else if (kind == Notice::Error) edge = t.err;
    m_notice->setStyleSheet(QStringLiteral(
        "QFrame#recNotice { background:%1; border:1px solid %2; border-left:4px solid %3; border-radius:4px; }"
        "QLabel#recNoticeText { color:%4; font-size:14px; font-weight:600; }")
        .arg(t.bgRow.name(), t.divider.name(), edge.name(),
             (kind == Notice::Good || kind == Notice::Info ? t.ink100 : edge.lighter(118)).name()));
    m_noticeText->setText(text);
    m_revealPath = revealPath;
    m_noticeReveal->setVisible(!revealPath.isEmpty());
    m_notice->show();
}

// ── Window events ────────────────────────────────────────────────────────

void RecorderWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_recording) reloadDevices();
    reflowChannels();
    refreshReadiness();
    m_tick->start();
    m_monitorTimer->stop();
    restartMonitoring();
}

void RecorderWindow::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    m_tick->stop();
    m_monitorTimer->stop();
    // Metering ends with the window. A take that's rolling does not.
    if (!m_recording && m_rec->isMonitoring()) m_rec->stopMonitoring();
    saveNow();
}

void RecorderWindow::closeEvent(QCloseEvent *event)
{
    saveNow();
    QWidget::closeEvent(event);
}

bool RecorderWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Resize) {
        if (m_channelScroll && watched == m_channelScroll->viewport()) reflowChannels();
        if (m_markers && watched == m_markers->viewport() && m_markersEmpty) {
            m_markersEmpty->setGeometry(m_markers->viewport()->rect().adjusted(16, 0, -16, 0));
            // The newest marker stays in view however the list is resized.
            if (m_markers->topLevelItemCount() > 0)
                QTimer::singleShot(0, m_markers, &QTreeWidget::scrollToBottom);
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace quewi::ui
