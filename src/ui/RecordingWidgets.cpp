#include "ui/RecordingWidgets.h"

#include <QButtonGroup>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QTimer>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace quewi::ui {

using record::ExportRequest;
using record::StemMix;

namespace {

constexpr int kRulerHeight = 50;
constexpr int kFlagBand = 20;           // the top of the ruler: marker flags
constexpr int kDragSlop = 3;
constexpr int kMeterWidth = 6;
const QChar kMinus(0x2212);

QFont monoFont(int px)
{
    QFont f;
    f.setFamilies({QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
                   QStringLiteral("SF Mono"), QStringLiteral("Menlo"), QStringLiteral("DejaVu Sans Mono")});
    f.setStyleHint(QFont::Monospace);
    f.setPixelSize(px);
    return f;
}

QColor withAlpha(QColor c, int alpha)
{
    c.setAlpha(alpha);
    return c;
}

// Linear peak → 0..1 along a meter (-60 dB … 0 dB).
float meterPosition(float linear)
{
    if (linear <= 0.001f) return 0.f;
    const float db = 20.f * std::log10(linear);
    return std::clamp((db + 60.f) / 60.f, 0.f, 1.f);
}

// A path on one line: the middle gives way, so the drive and the last folder
// (the parts that say where it is) both stay.
class PathLabel : public QLabel {
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setPen(palette().color(QPalette::WindowText));
        p.drawText(contentsRect(), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                   fontMetrics().elidedText(text(), Qt::ElideMiddle, contentsRect().width()));
    }
};

QLabel *caption(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text.toUpper(), parent);
    l->setStyleSheet(QStringLiteral("color:%1; font-size:11px; font-weight:600; letter-spacing:0.08em;")
                         .arg(Theme::tokens().ink60.name()));
    return l;
}

} // namespace

// ── Shared helpers ───────────────────────────────────────────────────────

QVector<QColor> stemPalette()
{
    // The theme's own state colours, and four neighbours at the same weight.
    return {QColor(0x6F, 0xAE, 0x63), QColor(0x4F, 0x8E, 0xAF), QColor(0xD7, 0xA2, 0x4E), QColor(0xC2, 0x6A, 0x55),
            QColor(0x7F, 0xB5, 0xA8), QColor(0xB5, 0xA4, 0x6A), QColor(0x8C, 0x9F, 0xB8), QColor(0xC4, 0x8A, 0x7A)};
}

QColor autoStemColor(int index)
{
    const QVector<QColor> p = stemPalette();
    return p[((index % p.size()) + p.size()) % p.size()];
}

QColor stemColor(const StemMix &s, int index)
{
    return s.color.isValid() ? s.color : autoStemColor(index);
}

QString gainText(double db)
{
    if (db <= -96.0) return QObject::tr("off");
    const double r = std::round(db * 10.0) / 10.0;
    if (std::abs(r) < 0.05) return QStringLiteral("0 dB");
    const bool whole = std::abs(r - std::round(r)) < 0.05;
    const QString n = QString::number(std::abs(r), 'f', whole ? 0 : 1);
    return (r < 0 ? QString(kMinus) : QStringLiteral("+")) + n + QStringLiteral(" dB");
}

QString panText(double pan)
{
    if (std::abs(pan) < 0.02) return QObject::tr("centre");
    const int n = int(std::round(std::abs(pan) * 100.0));
    return pan < 0 ? QObject::tr("left %1").arg(n) : QObject::tr("right %1").arg(n);
}

QString spanText(double seconds)
{
    seconds = std::max(0.0, seconds);
    if (seconds < 10.0) return QObject::tr("%1 s").arg(QString::number(seconds, 'f', seconds < 1.0 ? 2 : 1));
    const qint64 s = qint64(std::round(seconds));
    if (s < 60) return QObject::tr("%1 s").arg(s);
    if (s < 3600) return QObject::tr("%1 min %2 s").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
    return QObject::tr("%1 h %2 min").arg(s / 3600).arg((s / 60) % 60, 2, 10, QLatin1Char('0'));
}

QString clockText(double seconds)
{
    const qint64 s = qMax<qint64>(0, qint64(seconds));
    if (s >= 3600)
        return QStringLiteral("%1:%2:%3").arg(s / 3600).arg((s / 60) % 60, 2, 10, QLatin1Char('0'))
            .arg(s % 60, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}

double gainFromPosition(double position)
{
    if (position <= 0.004) return -120.0;
    return -60.0 + std::clamp(position, 0.0, 1.0) * 72.0;
}

double positionFromGain(double db)
{
    if (db <= -96.0) return 0.0;
    return std::clamp((db + 60.0) / 72.0, 0.0, 1.0);
}

QColor markerColor(TimelineMarker::Tone tone)
{
    const auto &t = Theme::tokens();
    switch (tone) {
    case TimelineMarker::Tone::Go:     return t.accent;
    case TimelineMarker::Tone::Manual: return t.loaded;
    case TimelineMarker::Tone::Alert:  return t.warnBright;
    case TimelineMarker::Tone::Fault:  return t.errBright;
    }
    return t.ink60;
}

// ── RecordingTimeline ────────────────────────────────────────────────────

RecordingTimeline::RecordingTimeline(QObject *parent) : QObject(parent) {}

void RecordingTimeline::setTake(qint64 frames, int sampleRate)
{
    m_frames = std::max<qint64>(0, frames);
    m_sampleRate = sampleRate > 0 ? sampleRate : 48000;
    m_fit = true;
    m_start = 0;
    m_spp = fitSamplesPerPixel();
    m_selFrom = m_selTo = 0;
    const qint64 before = m_playhead;
    m_playhead = 0;
    emit viewChanged();
    emit selectionChanged();
    emit playheadChanged(before, 0);
}

void RecordingTimeline::setViewWidth(int px)
{
    px = std::max(0, px);
    if (px == m_width) return;
    m_width = px;
    if (m_fit) {
        m_spp = fitSamplesPerPixel();
        m_start = 0;
    }
    clampView();
    emit viewChanged();
}

qint64 RecordingTimeline::viewEnd() const
{
    return std::min<qint64>(m_frames, m_start + qint64(std::ceil(m_width * m_spp)));
}

double RecordingTimeline::xForSample(qint64 sample) const
{
    return double(sample - m_start) / m_spp;
}

qint64 RecordingTimeline::sampleForX(double x) const
{
    return std::clamp<qint64>(m_start + qint64(std::llround(x * m_spp)), 0, m_frames);
}

double RecordingTimeline::fitSamplesPerPixel() const
{
    return std::max(1e-3, double(m_frames) / std::max(1, m_width));
}

double RecordingTimeline::minSamplesPerPixel() const
{
    // About 20 ms across a 1000-pixel lane: single cycles of a voice.
    return std::min(fitSamplesPerPixel(), m_sampleRate / 50000.0);
}

void RecordingTimeline::clampView()
{
    const double fit = fitSamplesPerPixel();
    m_spp = std::clamp(m_spp, minSamplesPerPixel(), fit);
    const qint64 maxStart = std::max<qint64>(0, m_frames - qint64(m_width * m_spp));
    m_start = std::clamp<qint64>(m_start, 0, maxStart);
}

void RecordingTimeline::setView(qint64 start, double samplesPerPixel)
{
    const qint64 beforeStart = m_start;
    const double beforeSpp = m_spp;
    m_spp = samplesPerPixel;
    m_start = start;
    m_fit = samplesPerPixel >= fitSamplesPerPixel() * 0.999;
    clampView();
    if (m_fit) m_start = 0;
    if (m_start != beforeStart || m_spp != beforeSpp) emit viewChanged();
}

void RecordingTimeline::setViewStart(qint64 start)
{
    const qint64 before = m_start;
    m_start = start;
    clampView();
    if (m_start != before) emit viewChanged();
}

void RecordingTimeline::zoomBy(double factor, double anchorX)
{
    if (factor <= 0.0) return;
    const double anchor = double(m_start) + anchorX * m_spp;
    const double spp = std::clamp(m_spp / factor, minSamplesPerPixel(), fitSamplesPerPixel());
    setView(qint64(std::llround(anchor - anchorX * spp)), spp);
}

void RecordingTimeline::fit()
{
    setView(0, fitSamplesPerPixel());
}

void RecordingTimeline::zoomToRange(qint64 from, qint64 to)
{
    if (to <= from || m_width <= 0) return;
    // A little air either side, so the edges of the range can be grabbed.
    const double spp = double(to - from) / (m_width * 0.9);
    setView(from - qint64(m_width * 0.05 * spp), spp);
}

void RecordingTimeline::reveal(qint64 sample)
{
    const double x = xForSample(sample);
    if (x >= 0 && x <= m_width - 1) return;
    setViewStart(sample - qint64(m_width * 0.2 * m_spp));
}

void RecordingTimeline::setSelection(qint64 a, qint64 b)
{
    a = std::clamp<qint64>(a, 0, m_frames);
    b = std::clamp<qint64>(b, 0, m_frames);
    if (a > b) std::swap(a, b);
    if (a == m_selFrom && b == m_selTo) return;
    m_selFrom = a;
    m_selTo = b;
    emit selectionChanged();
}

void RecordingTimeline::clearSelection()
{
    setSelection(0, 0);
}

void RecordingTimeline::setPlayhead(qint64 sample)
{
    sample = std::clamp<qint64>(sample, 0, m_frames);
    if (sample == m_playhead) return;
    const qint64 before = m_playhead;
    m_playhead = sample;
    emit playheadChanged(before, sample);
}

// ── TimelineRuler ────────────────────────────────────────────────────────

namespace {

struct Flag {
    int     index = -1;
    double  x = 0;
    QRectF  label;          // empty = no room for the name
    QString text;
};

// Where each marker's flag goes, and which of them have room for their name.
QVector<Flag> layoutFlags(const RecordingTimeline *tl, const QVector<TimelineMarker> &markers,
                          int width, const QFontMetrics &fm)
{
    QVector<Flag> out;
    for (int i = 0; i < markers.size(); ++i) {
        const double x = tl->xForSample(markers[i].sample);
        if (x < -200 || x > width + 4) continue;
        Flag f;
        f.index = i;
        f.x = x;
        out << f;
    }
    for (int i = 0; i < out.size(); ++i) {
        const double next = i + 1 < out.size() ? std::min(out[i + 1].x, double(width) + 6) : double(width) + 6;
        const double room = next - (out[i].x + 11) - 6;
        if (room < 34) continue;
        const QString text = fm.elidedText(markers[out[i].index].label, Qt::ElideRight, int(std::min(room, 210.0)));
        out[i].text = text;
        out[i].label = QRectF(out[i].x + 11, 1, fm.horizontalAdvance(text) + 2, kFlagBand - 2);
    }
    return out;
}

QFont flagFont(const QWidget *w)
{
    QFont f = w->font();
    f.setPixelSize(11);
    f.setWeight(QFont::Medium);
    return f;
}

} // namespace

TimelineRuler::TimelineRuler(RecordingTimeline *timeline, QWidget *parent)
    : QWidget(parent), m_timeline(timeline)
{
    Q_ASSERT(timeline);
    setFixedHeight(kRulerHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::IBeamCursor);
    setToolTip(tr("Click to move the playhead. Drag to select part of the recording. Click a flag to jump to that marker."));
    connect(timeline, &RecordingTimeline::viewChanged, this, qOverload<>(&QWidget::update));
    connect(timeline, &RecordingTimeline::selectionChanged, this, qOverload<>(&QWidget::update));
    connect(timeline, &RecordingTimeline::playheadChanged, this, qOverload<>(&QWidget::update));
}

QSize TimelineRuler::sizeHint() const { return {400, kRulerHeight}; }

void TimelineRuler::setMarkers(const QVector<TimelineMarker> &markers)
{
    m_markers = markers;
    update();
}

void TimelineRuler::setTimecode(std::function<QString(qint64)> timecodeAt, double startSecondsOfDay)
{
    m_timecodeAt = std::move(timecodeAt);
    m_startOfDay = startSecondsOfDay;
    update();
}

int TimelineRuler::markerAt(const QPoint &pos) const
{
    if (pos.y() > kFlagBand + 2) return -1;
    const QVector<Flag> flags = layoutFlags(m_timeline, m_markers, width(), QFontMetrics(flagFont(this)));
    // Flags can sit a few pixels apart with the whole show on screen: the
    // nearest one wins.
    int best = -1;
    double bestDistance = 1e9;
    for (const Flag &f : flags) {
        const bool onFlag = pos.x() >= f.x - 4 && pos.x() <= f.x + 10;
        const bool onLabel = !f.label.isEmpty() && f.label.adjusted(-2, 0, 2, 0).contains(QPointF(pos));
        if (!onFlag && !onLabel) continue;
        const double distance = onLabel && !onFlag ? 0.0 : std::abs(pos.x() - (f.x + 3));
        if (distance < bestDistance) { bestDistance = distance; best = f.index; }
    }
    return best;
}

QPoint TimelineRuler::flagPoint(int marker) const
{
    if (marker < 0 || marker >= m_markers.size()) return {-1, -1};
    return {int(std::lround(m_timeline->xForSample(m_markers[marker].sample))) + 3, 7};
}

void TimelineRuler::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // The ruler is exactly as wide as the waveforms under it.
    m_timeline->setViewWidth(width());
}

void TimelineRuler::paintEvent(QPaintEvent *)
{
    const auto &t = Theme::tokens();
    QPainter p(this);
    const int w = width(), h = height();
    p.fillRect(rect(), t.bgPanel);
    p.fillRect(0, kFlagBand, w, h - kFlagBand, t.bgRowAlt);
    p.fillRect(0, h - 1, w, 1, t.divider);

    const RecordingTimeline *tl = m_timeline;
    if (tl->frames() <= 0 || w <= 0) return;
    const double sr = tl->sampleRate();
    const double secPerPx = tl->samplesPerPixel() / sr;

    // Selection.
    if (tl->hasSelection()) {
        const double a = tl->xForSample(tl->selectionFrom()), b = tl->xForSample(tl->selectionTo());
        const QRectF sel(a, kFlagBand, std::max(1.0, b - a), h - kFlagBand - 1);
        p.fillRect(sel, withAlpha(t.accent, 56));
        p.fillRect(QRectF(a, kFlagBand, 1, h - kFlagBand - 1), t.accent);
        p.fillRect(QRectF(b - 1, kFlagBand, 1, h - kFlagBand - 1), t.accent);
    }

    // Ticks at round timecodes.
    static const double steps[] = {0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60,
                                   120, 300, 600, 900, 1800, 3600, 7200};
    double step = steps[std::size(steps) - 1];
    for (double s : steps)
        if (s / secPerPx >= 132.0) { step = s; break; }
    const double viewStartSec = double(tl->viewStart()) / sr;
    const double viewEndSec = viewStartSec + w * secPerPx;
    const double stepPx = step / secPerPx;
    const int minors = (step == 15 || step == 900) ? 3 : (step == 2 || step == 0.02 || step == 0.2 || step == 120 || step == 7200) ? 4 : 5;
    const QFont tcFont = monoFont(11);
    QFont smallFont = monoFont(10);
    const qint64 k0 = qint64(std::floor((m_startOfDay + viewStartSec) / step));
    for (qint64 k = k0;; ++k) {
        const double seconds = double(k) * step - m_startOfDay;
        if (seconds > viewEndSec) break;
        const double x = (seconds - viewStartSec) / secPerPx;
        for (int j = 1; j < minors; ++j) {
            const double mx = x + stepPx * j / minors;
            if (mx < 0 || mx > w) continue;
            if (seconds + step * j / minors < 0) continue;
            p.fillRect(QRectF(std::floor(mx), h - 6, 1, 5), t.outline);
        }
        if (seconds < -1e-9 || seconds > double(tl->frames()) / sr + 1e-9) continue;
        const qreal tx = std::floor(x);
        p.fillRect(QRectF(tx, kFlagBand + 2, 1, h - kFlagBand - 3), t.ink40);
        const qint64 sample = qint64(std::llround(seconds * sr));
        p.setFont(tcFont);
        p.setPen(t.ink100);
        const QString tc = m_timecodeAt ? m_timecodeAt(sample) : clockText(seconds);
        // A label that would be cut off by either edge says nothing instead.
        const qreal room = std::min<qreal>(stepPx - 8, w - (tx + 5));
        if (tx < -1 || room < QFontMetricsF(tcFont).horizontalAdvance(tc)) continue;
        p.drawText(QRectF(tx + 5, kFlagBand + 2, room, 14), Qt::AlignLeft | Qt::AlignVCenter, tc);
        p.setFont(smallFont);
        p.setPen(t.ink40);
        const QString since = step < 1.0 ? QStringLiteral("+%1 s").arg(QString::number(std::max(0.0, seconds), 'f', 2))
                                         : QStringLiteral("+") + clockText(std::max(0.0, seconds));
        p.drawText(QRectF(tx + 5, kFlagBand + 15, room, 13), Qt::AlignLeft | Qt::AlignVCenter, since);
    }

    // Dropouts: a red bar along the bottom, as long as what was lost.
    for (const TimelineMarker &m : m_markers) {
        if (m.length <= 0) continue;
        const double a = tl->xForSample(m.sample);
        const double len = std::max(3.0, double(m.length) / tl->samplesPerPixel());
        if (a + len < 0 || a > w) continue;
        p.fillRect(QRectF(a, h - 5, len, 4), markerColor(TimelineMarker::Tone::Fault));
    }

    // Marker flags.
    const QFont ff = flagFont(this);
    p.setFont(ff);
    p.setRenderHint(QPainter::Antialiasing, true);
    for (const Flag &f : layoutFlags(tl, m_markers, w, QFontMetrics(ff))) {
        const TimelineMarker &m = m_markers[f.index];
        const QColor c = markerColor(m.tone);
        const qreal x = std::floor(f.x) + 0.5;
        // The pole is solid by the flag and faint through the times, which stay readable.
        p.setPen(QPen(withAlpha(c, 170), 1));
        p.drawLine(QPointF(x, 3), QPointF(x, kFlagBand));
        p.setPen(QPen(withAlpha(c, 60), 1));
        p.drawLine(QPointF(x, kFlagBand), QPointF(x, h - 2));
        QPainterPath flag;
        flag.moveTo(x, 2.5);
        flag.lineTo(x + 8, 6.5);
        flag.lineTo(x, 10.5);
        flag.closeSubpath();
        p.fillPath(flag, c);
        if (!f.label.isEmpty()) {
            p.setPen(m.tone == TimelineMarker::Tone::Go ? t.ink100 : c.lighter(120));
            p.drawText(f.label, Qt::AlignLeft | Qt::AlignVCenter, f.text);
        }
    }

    // Playhead.
    const double px = tl->xForSample(tl->playhead());
    if (px >= -6 && px <= w + 6) {
        const qreal x = std::floor(px) + 0.5;
        p.setPen(QPen(t.ink100, 1));
        p.drawLine(QPointF(x, kFlagBand), QPointF(x, h));
        QPainterPath head;
        head.moveTo(x - 5, kFlagBand - 1);
        head.lineTo(x + 5, kFlagBand - 1);
        head.lineTo(x, kFlagBand + 6);
        head.closeSubpath();
        p.fillPath(head, t.ink100);
    }
}

void TimelineRuler::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) return;
    const int marker = markerAt(event->position().toPoint());
    if (marker >= 0) {
        emit markerClicked(marker);
        return;
    }
    m_pressed = true;
    m_dragging = false;
    m_pressX = int(event->position().x());
    m_pressSample = m_timeline->sampleForX(event->position().x());
}

void TimelineRuler::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_pressed) return;
    if (!m_dragging && std::abs(int(event->position().x()) - m_pressX) > kDragSlop) m_dragging = true;
    if (m_dragging) m_timeline->setSelection(m_pressSample, m_timeline->sampleForX(event->position().x()));
}

void TimelineRuler::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_pressed) return;
    m_pressed = false;
    if (!m_dragging) emit seekRequested(m_pressSample);
    m_dragging = false;
}

void TimelineRuler::wheelEvent(QWheelEvent *event)
{
    const QPoint d = event->angleDelta();
    if (event->modifiers() & Qt::ControlModifier) {
        m_timeline->zoomBy(std::pow(1.0018, d.y()), event->position().x());
    } else {
        const int amount = d.x() != 0 ? d.x() : d.y();
        m_timeline->setViewStart(m_timeline->viewStart()
                                 - qint64(amount / 120.0 * m_timeline->viewWidth() * 0.12 * m_timeline->samplesPerPixel()));
    }
    event->accept();
}

bool TimelineRuler::event(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        auto *he = static_cast<QHelpEvent *>(event);
        const int marker = markerAt(he->pos());
        if (marker >= 0) {
            const TimelineMarker &m = m_markers[marker];
            QToolTip::showText(he->globalPos(), tr("%1\n%2 — click to jump here").arg(m.label, m.timecode), this);
            return true;
        }
    }
    return QWidget::event(event);
}

// ── LaneSlider ───────────────────────────────────────────────────────────

LaneSlider::LaneSlider(Kind kind, QWidget *parent) : QWidget(parent), m_kind(kind)
{
    setFocusPolicy(Qt::TabFocus);
    setCursor(Qt::SizeHorCursor);
    setMinimumSize(36, 12);
    m_rest = kind == Kind::Pan ? 0.5 : positionFromGain(0.0);
    m_pos = m_rest;
}

void LaneSlider::setPosition(double position)
{
    position = std::clamp(position, 0.0, 1.0);
    if (position == m_pos) return;
    m_pos = position;
    update();
}

void LaneSlider::userMove(double position)
{
    position = std::clamp(position, 0.0, 1.0);
    if (position == m_pos) return;
    m_pos = position;
    update();
    emit moved(m_pos);
}

void LaneSlider::paintEvent(QPaintEvent *)
{
    const auto &t = Theme::tokens();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal inset = 5.0;
    const qreal trackW = width() - 2 * inset;
    const qreal cy = height() / 2.0;
    const auto xAt = [&](double pos) { return inset + trackW * pos; };

    p.setPen(Qt::NoPen);
    p.setBrush(t.outline);
    p.drawRoundedRect(QRectF(inset, cy - 1, trackW, 2), 1, 1);
    // What the fader adds up to: from off (level) or from the middle (pan).
    const qreal from = m_kind == Kind::Pan ? xAt(0.5) : xAt(0.0);
    const qreal to = xAt(m_pos);
    p.setBrush(t.ink60);
    p.drawRoundedRect(QRectF(std::min(from, to), cy - 1, std::abs(to - from), 2), 1, 1);
    // The resting point: 0 dB, or centre.
    p.setBrush(t.ink40);
    p.drawRect(QRectF(xAt(m_rest) - 0.5, cy - 5, 1, 3));

    const QRectF handle(to - 4, cy - 6, 8, 12);
    p.setBrush(m_held ? t.accent : (underMouse() ? t.accentHover : t.ink100));
    p.setPen(QPen(t.bgDeep, 1));
    p.drawRoundedRect(handle, 2, 2);
    if (hasFocus()) {
        p.setPen(QPen(t.outlineFocus, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(handle.adjusted(-2, -1.25, 2, 1.25), 3, 3);
    }
}

void LaneSlider::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) return;
    m_held = true;
    m_pressPos = m_pos;
    m_pressX = event->position().x();
    update();
    emit grabbed();
}

void LaneSlider::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_held) return;
    const double travel = std::max(1.0, double(width() - 10));
    double scale = 1.0;
    if (event->modifiers() & Qt::ShiftModifier) scale = 0.25;      // fine
    double pos = m_pressPos + (event->position().x() - m_pressX) / travel * scale;
    const double snap = m_kind == Kind::Pan ? 0.03 : 0.012;
    if (!(event->modifiers() & Qt::ShiftModifier) && std::abs(pos - m_rest) < snap) pos = m_rest;
    userMove(pos);
}

void LaneSlider::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_held) return;
    m_held = false;
    update();
    emit released();
}

void LaneSlider::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) return;
    m_held = true;
    m_pressPos = m_rest;
    m_pressX = event->position().x();
    emit grabbed();
    userMove(m_rest);
}

void LaneSlider::keyPressEvent(QKeyEvent *event)
{
    const double step = m_kind == Kind::Pan ? 0.05 : 1.0 / 72.0;       // 1 dB
    double to = m_pos;
    if (event->key() == Qt::Key_Left) to -= step;
    else if (event->key() == Qt::Key_Right) to += step;
    else if (event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Delete) to = m_rest;
    else { event->ignore(); return; }
    emit grabbed();
    userMove(to);
    emit released();
}

void LaneSlider::wheelEvent(QWheelEvent *event)
{
    event->ignore();        // the lanes scroll; a mix never changes by accident
}

// ── LaneToggle / LaneChip / LaneBadge ────────────────────────────────────

LaneToggle::LaneToggle(const QString &letter, const QColor &onColor, QWidget *parent)
    : QAbstractButton(parent), m_letter(letter), m_on(onColor)
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
}

void LaneToggle::paintEvent(QPaintEvent *)
{
    const auto &t = Theme::tokens();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool hover = underMouse() && isEnabled();
    const bool dots = m_letter == QStringLiteral("...");
    QColor fill = Qt::transparent, border = dots ? QColor(Qt::transparent) : t.outline, ink = t.ink60;
    if (isChecked()) {
        fill = hover ? m_on.lighter(112) : m_on;
        border = fill;
        ink = t.inkOnAccent;
    } else if (hover || isDown()) {
        fill = t.bgRowHover;
        border = t.ink40;
        ink = t.ink100;
    }
    p.setPen(QPen(border, 1));
    p.setBrush(fill);
    p.drawRoundedRect(r, 3, 3);
    if (hasFocus()) {
        p.setPen(QPen(t.outlineFocus, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
    }
    if (dots) {
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        const QPointF c = r.center();
        for (int i = -1; i <= 1; ++i) p.drawEllipse(QPointF(c.x() + i * 4.0, c.y()), 1.3, 1.3);
        return;
    }
    QFont f = font();
    f.setPixelSize(11);
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(ink);
    p.drawText(rect(), Qt::AlignCenter, m_letter);
}

LaneChip::LaneChip(QWidget *parent) : QAbstractButton(parent)
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
}

void LaneChip::setChip(const QColor &color, int number)
{
    m_color = color;
    m_number = number;
    setToolTip(QObject::tr("Stem %1. Click to change its colour.").arg(number));
    setAccessibleName(QObject::tr("Colour of stem %1").arg(number));
    update();
}

void LaneChip::paintEvent(QPaintEvent *)
{
    const auto &t = Theme::tokens();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(Qt::NoPen);
    p.setBrush(underMouse() ? m_color.lighter(114) : m_color);
    p.drawRoundedRect(r, 3, 3);
    QFont f = font();
    f.setPixelSize(11);
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(t.inkOnAccent);
    p.drawText(rect(), Qt::AlignCenter, QString::number(m_number));
}

LaneBadge::LaneBadge(QWidget *parent) : QAbstractButton(parent)
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setToolTip(QObject::tr("This stem has edits from the audio editor. They're applied when you play and export; "
                           "the recording itself is untouched. Click to open them or take them off."));
    setAccessibleName(QObject::tr("Edited"));
}

void LaneBadge::paintEvent(QPaintEvent *)
{
    const auto &t = Theme::tokens();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(rect()).adjusted(0.5, 1.5, -0.5, -1.5);
    const bool hover = underMouse();
    p.setPen(QPen(hasFocus() ? t.outlineFocus : t.accent, hasFocus() ? 1.5 : 1));
    p.setBrush(hover ? withAlpha(t.accent, 60) : withAlpha(t.accent, 26));
    p.drawRoundedRect(r, 3, 3);
    QFont f = font();
    f.setPixelSize(10);
    f.setWeight(QFont::DemiBold);
    f.setLetterSpacing(QFont::PercentageSpacing, 104);
    p.setFont(f);
    p.setPen(t.accentHover);
    p.drawText(rect(), Qt::AlignCenter, m_short ? QObject::tr("E") : QObject::tr("EDITED"));
}

// ── StemLane ─────────────────────────────────────────────────────────────

StemLane::StemLane(int index, RecordingTimeline *timeline, QWidget *parent)
    : QWidget(parent), m_index(index), m_timeline(timeline)
{
    Q_ASSERT(timeline);
    const auto &t = Theme::tokens();
    setObjectName(QStringLiteral("stemLane%1").arg(index));
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_OpaquePaintEvent, true);

    m_chip = new LaneChip(this);
    m_chip->setObjectName(QStringLiteral("stemChip"));
    connect(m_chip, &QAbstractButton::clicked, this, [this] {
        emit activated(m_index);
        emit menuRequested(m_index, m_chip->mapToGlobal(QPoint(0, m_chip->height() + 2)), Menu::Colour);
    });

    m_name = new QLineEdit(this);
    m_name->setObjectName(QStringLiteral("stemName"));
    m_name->setFrame(false);
    m_name->setMaxLength(60);
    m_name->setToolTip(tr("The stem's name. Exported files are named after it."));
    connect(m_name, &QLineEdit::editingFinished, this, [this] {
        const QString typed = m_name->text().trimmed();
        if (typed.isEmpty()) m_name->setText(m_stem.name);
        if (!m_name->hasFocus()) m_name->setCursorPosition(0);
        if (typed.isEmpty() || typed == m_stem.name) return;
        m_stem.name = typed;
        commit();
    });
    // Enter finishes the name and gives the keyboard back to the lane
    // (Space plays again, M and S work).
    // Once the key press itself is over, or the window would take that same
    // Enter as "open in the audio editor".
    connect(m_name, &QLineEdit::returnPressed, this, [this] {
        QTimer::singleShot(0, this, [this] { if (m_name->hasFocus()) setFocus(Qt::OtherFocusReason); });
    });

    m_badge = new LaneBadge(this);
    m_badge->setObjectName(QStringLiteral("stemEdited"));
    m_badge->hide();
    connect(m_badge, &QAbstractButton::clicked, this, [this] {
        emit activated(m_index);
        emit menuRequested(m_index, m_badge->mapToGlobal(QPoint(0, m_badge->height() + 2)), Menu::Edits);
    });

    m_mute = new LaneToggle(QStringLiteral("M"), t.err, this);
    m_mute->setObjectName(QStringLiteral("stemMute"));
    m_mute->setCheckable(true);
    m_mute->setToolTip(tr("Mute: leave this stem out of what you hear and out of the stereo mix. (M)"));
    m_mute->setAccessibleName(tr("Mute"));
    connect(m_mute, &QAbstractButton::clicked, this, [this](bool on) {
        emit activated(m_index);
        m_stem.mute = on;
        commit();
    });

    m_solo = new LaneToggle(QStringLiteral("S"), t.warnBright, this);
    m_solo->setObjectName(QStringLiteral("stemSolo"));
    m_solo->setCheckable(true);
    m_solo->setToolTip(tr("Solo: hear only this stem, and any others on solo. (S)"));
    m_solo->setAccessibleName(tr("Solo"));
    connect(m_solo, &QAbstractButton::clicked, this, [this](bool on) {
        emit activated(m_index);
        m_stem.solo = on;
        commit();
    });

    m_gain = new LaneSlider(LaneSlider::Kind::Level, this);
    m_gain->setObjectName(QStringLiteral("stemGain"));
    m_gain->setAccessibleName(tr("Level"));
    connect(m_gain, &LaneSlider::grabbed, this, [this] { emit activated(m_index); emit gestureStarted(); });
    connect(m_gain, &LaneSlider::released, this, &StemLane::gestureFinished);
    connect(m_gain, &LaneSlider::moved, this, [this](double pos) {
        m_stem.gainDb = gainFromPosition(pos);
        commit();
    });

    m_pan = new LaneSlider(LaneSlider::Kind::Pan, this);
    m_pan->setObjectName(QStringLiteral("stemPan"));
    m_pan->setAccessibleName(tr("Pan"));
    connect(m_pan, &LaneSlider::grabbed, this, [this] { emit activated(m_index); emit gestureStarted(); });
    connect(m_pan, &LaneSlider::released, this, &StemLane::gestureFinished);
    connect(m_pan, &LaneSlider::moved, this, [this](double pos) {
        m_stem.pan = std::clamp(pos * 2.0 - 1.0, -1.0, 1.0);
        commit();
    });

    m_more = new LaneToggle(QStringLiteral("..."), t.accent, this);
    m_more->setObjectName(QStringLiteral("stemMore"));
    m_more->setToolTip(tr("More for this stem: open it in the audio editor, change its colour, hide it…"));
    m_more->setAccessibleName(tr("More for this stem"));
    connect(m_more, &QAbstractButton::clicked, this, [this] {
        emit activated(m_index);
        emit menuRequested(m_index, m_more->mapToGlobal(QPoint(0, m_more->height() + 2)), Menu::Everything);
    });

    for (QWidget *w : {static_cast<QWidget *>(m_name), static_cast<QWidget *>(m_badge), static_cast<QWidget *>(m_mute),
                       static_cast<QWidget *>(m_solo), static_cast<QWidget *>(m_gain), static_cast<QWidget *>(m_pan),
                       static_cast<QWidget *>(m_more)})
        w->installEventFilter(this);

    connect(timeline, &RecordingTimeline::viewChanged, this, [this] { update(waveRect()); });
    connect(timeline, &RecordingTimeline::selectionChanged, this, [this] { update(waveRect()); });
    connect(timeline, &RecordingTimeline::playheadChanged, this, [this](qint64 before, qint64 now) {
        // Only the two slivers the playhead left and arrived at.
        const QRect wr = waveRect();
        for (qint64 s : {before, now}) {
            const double x = m_timeline->xForSample(s);
            if (x < -2 || x > wr.width() + 2) continue;
            update(QRect(wr.left() + int(std::floor(x)) - 1, 0, 3, height()).intersected(wr));
        }
    });

    setLaneHeight(48);
}

void StemLane::setStem(const StemMix &stem)
{
    m_stem = stem;
    if (!m_name->hasFocus() && m_name->text() != stem.name) {
        m_name->setText(stem.name);
        m_name->setCursorPosition(0);       // a long name shows its start, not its end
    }
    m_mute->setChecked(stem.mute);
    m_solo->setChecked(stem.solo);
    if (!m_gain->isHeld()) m_gain->setPosition(positionFromGain(stem.gainDb));
    if (!m_pan->isHeld()) m_pan->setPosition((std::clamp(stem.pan, -1.0, 1.0) + 1.0) / 2.0);
    m_gain->setToolTip(tr("Level: %1. Drag to change it, double-click for 0 dB. Hold Shift for fine steps.")
                           .arg(gainText(stem.gainDb)));
    m_pan->setToolTip(tr("Pan: %1. Where this stem sits, left to right, in the stereo mix. Double-click for centre.")
                          .arg(panText(stem.pan)));
    m_chip->setChip(stemColor(stem, m_index), m_index + 1);
    const bool badgeWas = m_badge->isVisibleTo(this);
    m_badge->setVisible(stem.edited());
    if (badgeWas != stem.edited()) layoutStrip();
    update();
}

void StemLane::commit()
{
    update(QRect(0, 0, kLaneHeaderWidth, height()));
    emit stemChanged(m_index, m_stem);
}

void StemLane::invalidatePeaks()
{
    m_peaksStart = -1;
    m_peaksWidth = 0;
    update(waveRect());
}

void StemLane::setBuildProgress(double progress)
{
    if (progress == m_buildProgress) return;
    const bool was = m_buildProgress >= 1.0;
    m_buildProgress = progress;
    if (m_building || was != (progress >= 1.0)) invalidatePeaks();
}

void StemLane::setLaneHeight(int height)
{
    height = std::clamp(height, kLaneHeightMin, kLaneHeightMax);
    setFixedHeight(height);
    layoutStrip();
    update();
}

void StemLane::setCurrent(bool current)
{
    if (m_current == current) return;
    m_current = current;
    update();
}

void StemLane::setSilenced(bool silenced)
{
    if (m_silenced == silenced) return;
    m_silenced = silenced;
    update(waveRect());
}

QRect StemLane::meterRect() const
{
    return QRect(kLaneHeaderWidth - kMeterWidth - 5, 3, kMeterWidth, std::max(4, height() - 7));
}

void StemLane::setLevel(float linearPeak)
{
    const float pos = meterPosition(linearPeak);
    const float beforeLevel = m_level, beforePeak = m_peakHold;
    const bool beforeClip = m_clipped;
    if (pos > m_level) m_level = pos;
    else               m_level = std::max(pos, m_level - 0.035f);
    if (pos >= m_peakHold) { m_peakHold = pos; m_peakHoldTicks = 30; }
    else if (m_peakHoldTicks > 0) --m_peakHoldTicks;
    else               m_peakHold = std::max(pos, m_peakHold - 0.02f);
    if (linearPeak >= 0.999f) m_clipped = true;
    if (m_level != beforeLevel || m_peakHold != beforePeak || m_clipped != beforeClip) update(meterRect());
}

void StemLane::resetMeter()
{
    m_level = 0.f;
    m_peakHold = 0.f;
    m_peakHoldTicks = 0;
    m_clipped = false;
    update(meterRect());
}

QRect StemLane::waveRect() const
{
    return QRect(kLaneHeaderWidth, 0, std::max(0, width() - kLaneHeaderWidth), std::max(0, height() - 1));
}

void StemLane::layoutStrip()
{
    const int h = height();
    const bool two = h >= kLaneTwoRowHeight;
    const int right = kLaneHeaderWidth - kMeterWidth - 10;      // where the meter's margin starts
    const bool edited = m_stem.edited();
    if (!two) {
        const int rowH = std::clamp(h - 5, 14, 20);
        const int y = (h - 1 - rowH) / 2;
        m_chip->setGeometry(5, y, 24, rowH);
        int x = right;
        m_more->setGeometry(x - 18, y, 18, rowH);   x -= 18 + 3;
        m_gain->setGeometry(x - 64, y, 64, rowH);   x -= 64 + 4;
        m_solo->setGeometry(x - 20, y, 20, rowH);   x -= 20 + 2;
        m_mute->setGeometry(x - 20, y, 20, rowH);   x -= 20 + 4;
        if (edited) { m_badge->setShort(true); m_badge->setGeometry(x - 16, y, 16, rowH); x -= 16 + 3; }
        m_name->setGeometry(32, y, std::max(20, x - 32), rowH);
        m_pan->hide();
        m_gainTextRect = QRect();
    } else {
        const int y1 = h >= 60 ? 7 : 4;
        const int rowH = 20;
        m_chip->setGeometry(5, y1, 24, rowH);
        int x = right;
        m_more->setGeometry(x - 18, y1, 18, rowH);  x -= 18 + 3;
        m_solo->setGeometry(x - 22, y1, 22, rowH);  x -= 22 + 2;
        m_mute->setGeometry(x - 22, y1, 22, rowH);  x -= 22 + 5;
        if (edited) { m_badge->setShort(false); m_badge->setGeometry(x - 50, y1, 50, rowH); x -= 50 + 4; }
        m_name->setGeometry(32, y1, std::max(20, x - 32), rowH);
        const int y2 = y1 + rowH + (h >= 60 ? 6 : 3);
        const int row2H = std::min(16, h - y2 - 3);
        m_gain->setGeometry(30, y2, 118, row2H);
        m_gainTextRect = QRect(150, y2, 52, row2H);
        m_pan->setGeometry(right - 66, y2, 66, row2H);
        m_pan->show();
    }
    QFont f = m_name->font();
    f.setPixelSize(two ? 13 : 12);
    m_name->setFont(f);
}

void StemLane::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    layoutStrip();
}

void StemLane::paintMeter(QPainter &p)
{
    const auto &t = Theme::tokens();
    const QRectF r(meterRect());
    p.setPen(Qt::NoPen);
    p.fillRect(r, t.bgDeep);
    if (m_level > 0.f) {
        const qreal hAll = r.height();
        const qreal yGreen = hAll * meterPosition(0.126f);     // -18 dB
        const qreal yAmber = hAll * meterPosition(0.501f);     // -6 dB
        const qreal fill = hAll * qreal(m_level);
        const auto slice = [&](qreal from, qreal to, const QColor &c) {
            to = std::min(to, fill);
            if (to <= from) return;
            p.fillRect(QRectF(r.left(), r.bottom() + 1 - to, r.width(), to - from), c);
        };
        slice(0, yGreen, t.running);
        slice(yGreen, yAmber, t.warn);
        slice(yAmber, hAll, t.err);
    }
    if (m_peakHold > 0.01f)
        p.fillRect(QRectF(r.left(), r.bottom() + 1 - std::max<qreal>(1.5, r.height() * qreal(m_peakHold)), r.width(), 1.5),
                   t.ink60);
    if (m_clipped) p.fillRect(QRectF(r.left(), r.top(), r.width(), 2), t.errBright);
}

void StemLane::paintWave(QPainter &p, const QRect &clip)
{
    const auto &t = Theme::tokens();
    const QRect wr = waveRect();
    const QRect area = wr.intersected(clip);
    if (area.isEmpty()) return;
    const RecordingTimeline *tl = m_timeline;

    p.fillRect(area, m_current ? t.bgRowAlt : t.bgDeep);
    const double endX = tl->xForSample(tl->frames());
    if (endX < wr.width())      // past the end of the take
        p.fillRect(QRectF(wr.left() + std::max(0.0, endX), wr.top(), wr.width(), wr.height()).toRect().intersected(area),
                   t.bgPanel);

    if (tl->hasSelection()) {
        const double a = tl->xForSample(tl->selectionFrom()), b = tl->xForSample(tl->selectionTo());
        const QRectF sel(wr.left() + a, wr.top(), std::max(1.0, b - a), wr.height());
        p.fillRect(sel.intersected(QRectF(area)), withAlpha(t.accent, 40));
    }

    // The waveform, fetched once for this view: a min/max pair per column.
    const int w = wr.width();
    if (m_peaksStart != tl->viewStart() || m_peaksSpp != tl->samplesPerPixel() || m_peaksWidth != w) {
        m_peaksStart = tl->viewStart();
        m_peaksSpp = tl->samplesPerPixel();
        m_peaksWidth = w;
        m_peaks.clear();
        const qint64 left = tl->frames() - m_peaksStart;
        const int cols = int(std::clamp<double>(std::ceil(double(left) / m_peaksSpp), 0.0, double(w)));
        bool ok = false;
        if (m_peakSource && cols > 0 && m_buildProgress >= 1.0)
            ok = m_peakSource(m_index, m_peaksStart, m_peaksStart + qint64(std::llround(cols * m_peaksSpp)), cols, &m_peaks);
        if (!ok) m_peaks.clear();
        m_building = !ok && cols > 0;
    }

    const qreal mid = wr.top() + wr.height() / 2.0;
    const qreal half = std::max(1.0, wr.height() / 2.0 - 1.0);
    QColor ink = stemColor(m_stem, m_index);
    if (m_silenced) ink = withAlpha(ink, 70);
    const int cols = int(m_peaks.size() / 2);
    if (cols > 0) {
        QVector<QLineF> lines;
        const int x0 = std::max(area.left(), wr.left());
        const int x1 = std::min(area.right(), wr.left() + cols - 1);
        lines.reserve(std::max(0, x1 - x0 + 1));
        for (int x = x0; x <= x1; ++x) {
            const int i = x - wr.left();
            const float lo = std::clamp(m_peaks[i * 2], -1.f, 1.f);
            const float hi = std::clamp(m_peaks[i * 2 + 1], -1.f, 1.f);
            qreal top = mid - hi * half, bottom = mid - lo * half;
            if (bottom - top < 1.0) { top = mid - 0.5; bottom = mid + 0.5; if (hi == 0.f && lo == 0.f) continue; }
            lines << QLineF(x + 0.5, top, x + 0.5, bottom);
        }
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(QPen(ink, 1));
        p.drawLines(lines);
        p.fillRect(QRectF(area.left(), mid, area.width(), 1).toRect(), withAlpha(ink, m_silenced ? 40 : 90));
    } else if (m_building) {
        p.fillRect(QRectF(area.left(), mid, area.width(), 1).toRect(), t.divider);
        // How far the drawing has got, along the bottom of the lane.
        const int done = int(wr.width() * std::clamp(m_buildProgress, 0.0, 1.0));
        p.fillRect(QRect(wr.left(), wr.bottom() - 1, done, 2).intersected(area), t.loaded);
        if (wr.height() >= 16) {
            QFont f = font();
            f.setPixelSize(11);
            p.setFont(f);
            p.setPen(t.ink40);
            p.drawText(wr.adjusted(10, 0, -10, 0), Qt::AlignLeft | Qt::AlignVCenter,
                       tr("Drawing the waveform… %1%").arg(int(std::clamp(m_buildProgress, 0.0, 1.0) * 100.0)));
        }
    }

    // Markers and dropouts run down through every lane.
    if (m_markers) {
        for (const TimelineMarker &m : *m_markers) {
            const double x = tl->xForSample(m.sample);
            if (m.length > 0) {
                const double len = std::max(2.0, double(m.length) / tl->samplesPerPixel());
                p.fillRect(QRectF(wr.left() + x, wr.top(), len, wr.height()).intersected(QRectF(area)),
                           withAlpha(markerColor(TimelineMarker::Tone::Fault), 70));
                continue;
            }
            const int px = wr.left() + int(std::floor(x));
            if (px < area.left() || px > area.right()) continue;
            p.fillRect(QRect(px, wr.top(), 1, wr.height()), withAlpha(markerColor(m.tone), 54));
        }
    }

    if (tl->hasSelection()) {
        for (qint64 s : {tl->selectionFrom(), tl->selectionTo()}) {
            const int px = wr.left() + int(std::floor(tl->xForSample(s))) - (s == tl->selectionTo() ? 1 : 0);
            if (px >= area.left() && px <= area.right()) p.fillRect(QRect(px, wr.top(), 1, wr.height()), withAlpha(t.accent, 200));
        }
    }

    const int ph = wr.left() + int(std::floor(tl->xForSample(tl->playhead())));
    if (ph >= area.left() && ph <= area.right() && ph >= wr.left())
        p.fillRect(QRect(ph, wr.top(), 1, wr.height()), t.ink100);
}

void StemLane::paintEvent(QPaintEvent *event)
{
    const auto &t = Theme::tokens();
    QPainter p(this);
    const QRect clip = event->rect();
    const QRect strip(0, 0, kLaneHeaderWidth, height());
    if (clip.intersects(strip)) {
        p.fillRect(strip, m_current ? t.bgRowSelected : t.bgPanel);
        if (m_current) p.fillRect(0, 0, 2, height() - 1, t.accent);
        if (!m_gainTextRect.isEmpty()) {
            QFont f = font();
            f.setPixelSize(11);
            p.setFont(f);
            p.setPen(m_stem.gainDb <= -96.0 ? t.err.lighter(120) : t.ink60);
            p.drawText(m_gainTextRect, Qt::AlignLeft | Qt::AlignVCenter, gainText(m_stem.gainDb));
        }
        paintMeter(p);
        p.fillRect(kLaneHeaderWidth - 1, 0, 1, height(), t.divider);
    }
    paintWave(p, clip);
    p.fillRect(QRect(0, height() - 1, width(), 1).intersected(clip), t.divider);
}

void StemLane::mousePressEvent(QMouseEvent *event)
{
    setFocus(Qt::MouseFocusReason);
    emit activated(m_index);
    if (event->button() != Qt::LeftButton || !waveRect().contains(event->position().toPoint())) return;
    m_pressed = true;
    m_dragging = false;
    m_pressX = int(event->position().x());
    m_pressSample = m_timeline->sampleForX(event->position().x() - kLaneHeaderWidth);
}

void StemLane::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_pressed) return;
    if (!m_dragging && std::abs(int(event->position().x()) - m_pressX) > kDragSlop) m_dragging = true;
    if (m_dragging)
        m_timeline->setSelection(m_pressSample, m_timeline->sampleForX(event->position().x() - kLaneHeaderWidth));
}

void StemLane::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_pressed) return;
    m_pressed = false;
    if (!m_dragging) emit seekRequested(m_pressSample);
    m_dragging = false;
}

void StemLane::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) return;
    emit activated(m_index);
    if (waveRect().contains(event->position().toPoint())) emit editRequested(m_index);
}

void StemLane::wheelEvent(QWheelEvent *event)
{
    const QPoint d = event->angleDelta();
    if (event->modifiers() & Qt::ControlModifier) {
        m_timeline->zoomBy(std::pow(1.0018, d.y()), std::max(0.0, event->position().x() - kLaneHeaderWidth));
        event->accept();
    } else if ((event->modifiers() & Qt::ShiftModifier) || (d.x() != 0 && d.y() == 0)) {
        const int amount = d.x() != 0 ? d.x() : d.y();
        m_timeline->setViewStart(m_timeline->viewStart()
                                 - qint64(amount / 120.0 * m_timeline->viewWidth() * 0.12 * m_timeline->samplesPerPixel()));
        event->accept();
    } else {
        event->ignore();    // the list of lanes scrolls
    }
}

void StemLane::contextMenuEvent(QContextMenuEvent *event)
{
    emit activated(m_index);
    QPoint at = event->globalPos();
    if (event->reason() == QContextMenuEvent::Keyboard) at = mapToGlobal(QPoint(32, height()));
    emit menuRequested(m_index, at, Menu::Everything);
}

void StemLane::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    emit activated(m_index);
}

bool StemLane::eventFilter(QObject *watched, QEvent *event)
{
    // Tabbing into a lane's name or fader makes it the current lane.
    if (event->type() == QEvent::FocusIn && watched->parent() == this) emit activated(m_index);
    return QWidget::eventFilter(watched, event);
}

// ── RecordingExportDialog ────────────────────────────────────────────────

RecordingExportDialog::RecordingExportDialog(record::RecordingSession *session, QWidget *parent)
    : QDialog(parent), m_session(session)
{
    Q_ASSERT(session);
    const auto &t = Theme::tokens();
    setObjectName(QStringLiteral("recordingExport"));
    setWindowTitle(tr("Export from this recording"));
    setMinimumWidth(560);

    const QFileInfo wav(session->wavPath());
    const QString take = wav.completeBaseName();
    const QString dir = wav.path();
    m_folder = QDir(dir).filePath(tr("%1 stems").arg(take));
    m_mixPath = QDir(dir).filePath(tr("%1 mix.wav").arg(take));
    m_multiPath = QDir(dir).filePath(tr("%1 stems.wav").arg(take));

    const QString hint = QStringLiteral("color:%1; font-size:12px;").arg(t.ink60.name());
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(20, 18, 20, 16);
    root->setSpacing(8);

    const auto choice = [&](const QString &name, const QString &title, const QString &what, QButtonGroup *group) {
        auto *r = new QRadioButton(title, this);
        r->setObjectName(name);
        r->setToolTip(what);
        group->addButton(r);
        connect(r, &QRadioButton::toggled, this, &RecordingExportDialog::refresh);
        return r;
    };
    const auto hintLabel = [&](const QString &text) {
        auto *l = new QLabel(text, this);
        l->setWordWrap(true);
        l->setStyleSheet(hint);
        l->setContentsMargins(26, 0, 0, 4);
        return l;
    };

    // ── What ──
    root->addWidget(caption(tr("What to make"), this));
    auto *kinds = new QButtonGroup(this);
    m_kindStems = choice(QStringLiteral("exportKindStems"), tr("Separate stem files"),
                         tr("One audio file for each stem you tick."), kinds);
    root->addWidget(m_kindStems);
    root->addWidget(hintLabel(tr("One file per stem, to open in any audio program or send to someone.")));
    m_kindMix = choice(QStringLiteral("exportKindMix"), tr("One stereo mix"),
                       tr("A single stereo file of the mix as you hear it in this window."), kinds);
    root->addWidget(m_kindMix);
    root->addWidget(hintLabel(tr("A single stereo file that sounds like this window does: levels, pan, mute, solo and edits.")));
    m_kindMulti = choice(QStringLiteral("exportKindMulti"), tr("One multitrack file"),
                         tr("A single file with the ticked stems inside it, one channel each."), kinds);
    root->addWidget(m_kindMulti);
    root->addWidget(hintLabel(tr("A single file with the ticked stems inside, one channel each — like the recording itself.")));
    m_kindStems->setChecked(true);

    // ── Which stems ──
    m_stemBox = new QWidget(this);
    auto *sb = new QVBoxLayout(m_stemBox);
    sb->setContentsMargins(0, 6, 0, 0);
    sb->setSpacing(6);
    auto *stemTop = new QHBoxLayout();
    stemTop->setSpacing(8);
    stemTop->addWidget(caption(tr("Which stems"), m_stemBox));
    m_stemCount = new QLabel(m_stemBox);
    m_stemCount->setObjectName(QStringLiteral("exportStemCount"));
    m_stemCount->setStyleSheet(hint);
    stemTop->addWidget(m_stemCount);
    stemTop->addStretch(1);
    const auto quick = [&](const QString &name, const QString &text, const QString &tip, std::function<bool(int)> want) {
        auto *b = new QPushButton(text, m_stemBox);
        b->setObjectName(name);
        b->setProperty("rwQuick", true);
        b->setToolTip(tip);
        connect(b, &QPushButton::clicked, this, [this, want] {
            QVector<int> pick;
            for (int i = 0; i < m_session->stemCount(); ++i)
                if (want(i)) pick << i;
            setChosenStems(pick);
        });
        stemTop->addWidget(b);
    };
    quick(QStringLiteral("exportStemsAll"), tr("All"), tr("Tick every stem."), [](int) { return true; });
    quick(QStringLiteral("exportStemsShown"), tr("Only shown"), tr("Tick the stems that aren't hidden in the window."),
          [this](int i) { return !m_session->stem(i).hidden; });
    quick(QStringLiteral("exportStemsNone"), tr("None"), tr("Untick every stem."), [](int) { return false; });
    sb->addLayout(stemTop);
    m_stemList = new QListWidget(m_stemBox);
    m_stemList->setObjectName(QStringLiteral("exportStemList"));
    m_stemList->setMinimumHeight(150);
    m_stemList->setMaximumHeight(230);
    m_stemList->setStyleSheet(QStringLiteral("QListWidget#exportStemList::item { padding:2px 4px; }"));
    m_stemList->setUniformItemSizes(true);
    connect(m_stemList, &QListWidget::itemChanged, this, &RecordingExportDialog::refresh);
    sb->addWidget(m_stemList);
    root->addWidget(m_stemBox);
    m_mixNote = new QLabel(tr("The mix uses every stem that isn't muted, at the levels set in the window."), this);
    m_mixNote->setWordWrap(true);
    m_mixNote->setStyleSheet(hint);
    root->addWidget(m_mixNote);

    // ── How much / how ──
    auto *grid = new QGridLayout();
    grid->setContentsMargins(0, 6, 0, 0);
    grid->setHorizontalSpacing(18);
    grid->setVerticalSpacing(6);
    grid->setColumnStretch(1, 1);
    int row = 0;
    const auto pair = [&](const QString &title, QRadioButton *a, QRadioButton *b) {
        auto *c = caption(title, this);
        grid->addWidget(c, row, 0, Qt::AlignLeft | Qt::AlignTop);
        auto *v = new QVBoxLayout();
        v->setSpacing(4);
        v->addWidget(a);
        v->addWidget(b);
        grid->addLayout(v, row, 1);
        ++row;
    };
    auto *ranges = new QButtonGroup(this);
    m_rangeWhole = choice(QStringLiteral("exportRangeWhole"), tr("The whole recording"), QString(), ranges);
    m_rangeSelection = choice(QStringLiteral("exportRangeSelection"), tr("Only the selected part"),
                              tr("Drag across the timeline in the window to select part of the recording."), ranges);
    m_rangeWhole->setChecked(true);
    pair(tr("How much"), m_rangeWhole, m_rangeSelection);
    auto *edits = new QButtonGroup(this);
    m_editsApplied = choice(QStringLiteral("exportEditsApplied"), tr("With the edits made in the audio editor"),
                            tr("Trims, fades, cut-outs and effects are in the exported files."), edits);
    m_editsRaw = choice(QStringLiteral("exportEditsRaw"), tr("Exactly as recorded, no edits"),
                        tr("The untouched audio from the recording."), edits);
    m_editsApplied->setChecked(true);
    pair(tr("Sound"), m_editsApplied, m_editsRaw);
    auto *formats = new QButtonGroup(this);
    m_format24 = choice(QStringLiteral("exportFormat24"), tr("24-bit — plays everywhere"),
                        tr("The usual choice. The same quality the console sends."), formats);
    m_formatFloat = choice(QStringLiteral("exportFormatFloat"), tr("32-bit float — bigger files, can't clip"),
                           tr("Keeps anything louder than full level. Files are a third bigger."), formats);
    m_format24->setChecked(true);
    pair(tr("Format"), m_format24, m_formatFloat);

    m_targetCaption = caption(tr("Save in"), this);
    grid->addWidget(m_targetCaption, row, 0, Qt::AlignLeft | Qt::AlignVCenter);
    auto *targetRow = new QHBoxLayout();
    targetRow->setSpacing(8);
    m_target = new PathLabel(this);
    m_target->setObjectName(QStringLiteral("exportTarget"));
    m_target->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_target->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_target->setMinimumWidth(60);
    targetRow->addWidget(m_target, 1);
    m_choose = new QPushButton(this);
    m_choose->setObjectName(QStringLiteral("exportChoose"));
    m_choose->setProperty("rwQuick", true);
    connect(m_choose, &QPushButton::clicked, this, &RecordingExportDialog::chooseTarget);
    targetRow->addWidget(m_choose);
    grid->addLayout(targetRow, row, 1);
    root->addLayout(grid);

    // ── Why not / progress / result ──
    m_whyNot = new QLabel(this);
    m_whyNot->setObjectName(QStringLiteral("exportWhyNot"));
    m_whyNot->setWordWrap(true);
    m_whyNot->setStyleSheet(QStringLiteral("color:%1; font-weight:600; padding-top:6px;").arg(t.warn.name()));
    root->addWidget(m_whyNot);

    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("exportProgress"));
    m_progress->setRange(0, 1000);
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(6);
    m_progress->hide();
    root->addWidget(m_progress);
    auto *statusRow = new QHBoxLayout();
    statusRow->setSpacing(10);
    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("exportStatus"));
    m_status->setWordWrap(true);
    statusRow->addWidget(m_status, 1);
    m_reveal = new QPushButton(tr("Show in folder"), this);
    m_reveal->setObjectName(QStringLiteral("exportReveal"));
    m_reveal->setProperty("rwQuick", true);
    m_reveal->hide();
    connect(m_reveal, &QPushButton::clicked, this, [this] {
        if (!m_revealPath.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(m_revealPath));
    });
    statusRow->addWidget(m_reveal, 0, Qt::AlignTop);
    root->addLayout(statusRow);
    m_status->hide();

    root->addStretch(1);
    auto *buttons = new QHBoxLayout();
    buttons->setContentsMargins(0, 6, 0, 0);
    buttons->addStretch(1);
    m_close = new QPushButton(tr("Close"), this);
    m_close->setObjectName(QStringLiteral("exportClose"));
    m_close->setAutoDefault(false);
    connect(m_close, &QPushButton::clicked, this, [this] {
        if (m_busy) m_session->cancelExport();
        else close();
    });
    buttons->addWidget(m_close);
    m_export = new QPushButton(tr("Export"), this);
    m_export->setObjectName(QStringLiteral("exportGo"));
    m_export->setProperty("rwPrimary", true);
    m_export->setDefault(true);
    connect(m_export, &QPushButton::clicked, this, &RecordingExportDialog::startExport);
    buttons->addWidget(m_export);
    root->addLayout(buttons);

    connect(session, &record::RecordingSession::stemsChanged, this, [this] { rebuildStemList(); refresh(); });
    connect(session, &record::RecordingSession::exportProgress, this, [this](double progress, const QString &what) {
        if (!m_busy) return;
        m_progress->setValue(int(std::clamp(progress, 0.0, 1.0) * 1000.0));
        m_status->setText(what.isEmpty() ? tr("Exporting…") : tr("Exporting — %1").arg(what));
    });
    connect(session, &record::RecordingSession::exportFinished, this,
            [this](bool ok, const QString &message, const QStringList &files) {
        if (!m_busy) return;
        setBusy(false);
        const auto &tk = Theme::tokens();
        m_status->setStyleSheet(QStringLiteral("color:%1; font-weight:600;").arg((ok ? tk.running : tk.err.lighter(118)).name()));
        m_status->setText(message.isEmpty() ? (ok ? tr("Export finished.") : tr("The export didn't finish.")) : message);
        m_status->show();
        m_revealPath = ok && !files.isEmpty() ? QFileInfo(files.first()).path() : QString();
        m_reveal->setVisible(!m_revealPath.isEmpty());
        refresh();
    });

    rebuildStemList();
    refresh();
}

void RecordingExportDialog::rebuildStemList()
{
    // Keep what was ticked, by stem; a first fill ticks the stems that are shown.
    const bool first = m_stemList->count() == 0;
    const QVector<int> before = chosenStems();
    const QSignalBlocker block(m_stemList);
    m_stemList->clear();
    for (int i = 0; i < m_session->stemCount(); ++i) {
        const StemMix &s = m_session->stem(i);
        QString text = QStringLiteral("%1   %2").arg(i + 1, 2, 10, QLatin1Char('0')).arg(s.name);
        if (s.edited()) text += tr("   · edited");
        if (s.hidden) text += tr("   · hidden");
        auto *item = new QListWidgetItem(text, m_stemList);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
        const bool on = first ? !s.hidden : before.contains(i);
        item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    }
}

void RecordingExportDialog::setSelection(qint64 from, qint64 to)
{
    m_selFrom = from;
    m_selTo = to;
    if (to <= from && m_rangeSelection->isChecked()) m_rangeWhole->setChecked(true);
    refresh();
}

void RecordingExportDialog::setKind(ExportRequest::Kind kind)
{
    (kind == ExportRequest::Kind::Stems ? m_kindStems
        : kind == ExportRequest::Kind::Mixdown ? m_kindMix : m_kindMulti)->setChecked(true);
    refresh();
}

ExportRequest::Kind RecordingExportDialog::kind() const
{
    if (m_kindMix->isChecked()) return ExportRequest::Kind::Mixdown;
    if (m_kindMulti->isChecked()) return ExportRequest::Kind::Multitrack;
    return ExportRequest::Kind::Stems;
}

void RecordingExportDialog::setChosenStems(const QVector<int> &stems)
{
    {
        const QSignalBlocker block(m_stemList);
        for (int i = 0; i < m_stemList->count(); ++i)
            m_stemList->item(i)->setCheckState(stems.contains(i) ? Qt::Checked : Qt::Unchecked);
    }
    refresh();
}

QVector<int> RecordingExportDialog::chosenStems() const
{
    QVector<int> out;
    for (int i = 0; i < m_stemList->count(); ++i)
        if (m_stemList->item(i)->checkState() == Qt::Checked) out << i;
    return out;
}

void RecordingExportDialog::setOnlySelection(bool on)
{
    (on && m_selTo > m_selFrom ? m_rangeSelection : m_rangeWhole)->setChecked(true);
    refresh();
}

void RecordingExportDialog::setApplyEdits(bool on)
{
    (on ? m_editsApplied : m_editsRaw)->setChecked(true);
    refresh();
}

void RecordingExportDialog::setFloat32(bool on)
{
    (on ? m_formatFloat : m_format24)->setChecked(true);
    refresh();
}

void RecordingExportDialog::setFolder(const QString &folder)
{
    m_folder = folder;
    refresh();
}

void RecordingExportDialog::setFilePath(const QString &path)
{
    if (kind() == ExportRequest::Kind::Multitrack) m_multiPath = path;
    else m_mixPath = path;
    refresh();
}

QString RecordingExportDialog::currentTarget() const
{
    switch (kind()) {
    case ExportRequest::Kind::Stems:      return m_folder;
    case ExportRequest::Kind::Mixdown:    return m_mixPath;
    case ExportRequest::Kind::Multitrack: return m_multiPath;
    }
    return {};
}

ExportRequest RecordingExportDialog::request() const
{
    ExportRequest r;
    r.kind = kind();
    if (r.kind != ExportRequest::Kind::Mixdown) r.stems = chosenStems();
    if (m_rangeSelection->isChecked() && m_selTo > m_selFrom) {
        r.fromSample = m_selFrom;
        r.toSample = m_selTo;
    }
    if (r.kind == ExportRequest::Kind::Stems) r.folder = m_folder;
    else r.path = currentTarget();
    r.applyEdits = r.kind == ExportRequest::Kind::Mixdown || m_editsApplied->isChecked();
    r.float32 = m_formatFloat->isChecked();
    return r;
}

QString RecordingExportDialog::whyNot() const
{
    const ExportRequest r = request();
    // An empty list would mean "every stem that's shown" to the engine.
    if (r.kind != ExportRequest::Kind::Mixdown && r.stems.isEmpty()) return tr("Tick at least one stem to export.");
    return m_session->whyNotExport(r);
}

void RecordingExportDialog::refresh()
{
    if (!m_export) return;      // still being built
    const ExportRequest::Kind k = kind();
    const bool mix = k == ExportRequest::Kind::Mixdown;
    const bool hasSel = m_selTo > m_selFrom;
    const int sr = std::max(1, m_session->sampleRate());

    m_stemBox->setVisible(!mix);
    m_mixNote->setVisible(mix);
    m_stemCount->setText(tr("%1 of %2").arg(chosenStems().size()).arg(m_session->stemCount()));

    m_rangeWhole->setText(tr("The whole recording (%1)").arg(spanText(m_session->seconds())));
    m_rangeSelection->setEnabled(hasSel && !m_busy);
    m_rangeSelection->setText(hasSel
        ? tr("Only the selected part: %1 to %2 (%3)").arg(m_session->timecodeAt(m_selFrom), m_session->timecodeAt(m_selTo),
                                                         spanText(double(m_selTo - m_selFrom) / sr))
        : tr("Only the selected part (nothing is selected — drag across the timeline first)"));

    m_editsApplied->setEnabled(!mix && !m_busy);
    m_editsRaw->setEnabled(!mix && !m_busy);
    if (mix) m_editsApplied->setChecked(true);

    m_targetCaption->setText((k == ExportRequest::Kind::Stems ? tr("Save in folder") : tr("Save as")).toUpper());
    m_choose->setText(k == ExportRequest::Kind::Stems ? tr("Choose folder…") : tr("Choose file…"));
    const QString target = currentTarget();
    m_target->setText(target.isEmpty() ? tr("Nowhere chosen yet") : QDir::toNativeSeparators(target));
    m_target->setToolTip(QDir::toNativeSeparators(target));

    for (QWidget *w : {static_cast<QWidget *>(m_kindStems), static_cast<QWidget *>(m_kindMix),
                       static_cast<QWidget *>(m_kindMulti), static_cast<QWidget *>(m_stemBox),
                       static_cast<QWidget *>(m_rangeWhole), static_cast<QWidget *>(m_format24),
                       static_cast<QWidget *>(m_formatFloat), static_cast<QWidget *>(m_choose)})
        w->setEnabled(!m_busy);

    const QString why = m_busy ? QString() : whyNot();
    m_whyNot->setText(why);
    m_whyNot->setVisible(!why.isEmpty());
    const bool otherExport = !m_busy && m_session->isExporting();
    m_export->setEnabled(!m_busy && why.isEmpty() && !otherExport);
    m_export->setToolTip(why.isEmpty() ? (otherExport ? tr("Another export is still running.") : QString()) : why);
    m_close->setText(m_busy ? tr("Stop the export") : tr("Close"));
}

void RecordingExportDialog::setBusy(bool busy)
{
    m_busy = busy;
    m_progress->setVisible(busy);
    if (busy) {
        m_progress->setValue(0);
        m_status->setStyleSheet(QStringLiteral("color:%1;").arg(Theme::tokens().ink60.name()));
        m_status->setText(tr("Exporting…"));
        m_status->show();
        m_reveal->hide();
        m_revealPath.clear();
    }
    refresh();
}

void RecordingExportDialog::startExport()
{
    if (m_busy || m_session->isExporting() || !whyNot().isEmpty()) { refresh(); return; }
    const ExportRequest r = request();
    setBusy(true);
    emit exportStarted(r);
    m_session->startExport(r);
}

void RecordingExportDialog::chooseTarget()
{
    const ExportRequest::Kind k = kind();
    if (k == ExportRequest::Kind::Stems) {
        QString start = m_folder;
        while (!start.isEmpty() && !QFileInfo(start).isDir()) {
            const QString up = QFileInfo(start).absolutePath();
            if (up == start) break;
            start = up;
        }
        const QString picked = QFileDialog::getExistingDirectory(this, tr("Folder for the stem files"), start);
        if (!picked.isEmpty()) m_folder = picked;
    } else {
        const QString picked = QFileDialog::getSaveFileName(this, tr("Save the exported file as"), currentTarget(),
                                                            tr("WAV audio (*.wav)"));
        if (!picked.isEmpty()) setFilePath(picked);
    }
    refresh();
}

void RecordingExportDialog::reject()
{
    // Esc never throws away an export that's running; "Stop the export" does.
    if (m_busy) return;
    QDialog::reject();
}

void RecordingExportDialog::closeEvent(QCloseEvent *event)
{
    // Closing the dialog leaves a running export running; the window says when it's done.
    QDialog::closeEvent(event);
}

} // namespace quewi::ui
