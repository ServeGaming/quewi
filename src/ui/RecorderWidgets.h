#pragma once

// Small painted widgets for the Record Show window (ui::RecorderWindow).
// Header-only and deliberately not Q_OBJECTs, like LevelMeter: setters and a
// paintEvent, nothing moc needs.

#include "ui/Theme.h"

#include <QAbstractButton>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QWidget>

#include <algorithm>
#include <cmath>

namespace quewi::ui {

// A horizontal input meter: -60 dB … 0 dB, green to -18, amber to -6, red
// above, a peak-hold tick, and a clip cap that stays lit until reset().
// Feed it the linear peak since the last tick (~30 Hz).
class RecorderMeter : public QWidget {
public:
    explicit RecorderMeter(QWidget *parent = nullptr) : QWidget(parent)
    {
        setMinimumWidth(48);
        setFixedHeight(10);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAttribute(Qt::WA_OpaquePaintEvent, false);
    }

    void setLevel(float linear)
    {
        const float pos = position(linear);
        const float before = m_level, beforePeak = m_peak;
        const bool beforeClip = m_clipped;
        if (pos > m_level) m_level = pos;                               // fast attack
        else               m_level = std::max(pos, m_level - 0.035f);   // ~1 s fall
        if (pos >= m_peak) { m_peak = pos; m_peakHold = 30; }
        else if (m_peakHold > 0) --m_peakHold;
        else               m_peak = std::max(pos, m_peak - 0.02f);
        if (linear >= 0.999f) m_clipped = true;
        if (m_level != before || m_peak != beforePeak || m_clipped != beforeClip) update();
    }

    // Dim, empty track: a channel that isn't being recorded.
    void setLive(bool live)
    {
        if (m_live == live) return;
        m_live = live;
        if (!live) { m_level = 0.f; m_peak = 0.f; }
        update();
    }
    bool isLive() const { return m_live; }

    void reset() { m_level = 0.f; m_peak = 0.f; m_peakHold = 0; m_clipped = false; update(); }
    bool clipped() const { return m_clipped; }
    float shown() const { return m_level; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const auto &t = Theme::tokens();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r = QRectF(rect()).adjusted(0, 1, 0, -1);
        const qreal capW = 5.0;
        const QRectF track(r.left(), r.top(), r.width() - capW - 2.0, r.height());
        const QRectF cap(r.right() - capW, r.top(), capW, r.height());

        QColor trackColor = t.bgInteractive;
        if (!m_live) trackColor = t.bgRow;
        p.setPen(Qt::NoPen);
        p.setBrush(trackColor);
        p.drawRoundedRect(track, 2, 2);
        p.setBrush(m_clipped ? t.errBright : trackColor);
        p.drawRoundedRect(cap, 2, 2);
        if (!m_live) return;

        // Zones are painted as slices of one bar, so the colour says where
        // the level is rather than how the bar is tinted.
        const qreal w = track.width();
        const qreal xGreen = w * position(0.126f);   // -18 dB
        const qreal xAmber = w * position(0.501f);   // -6 dB
        const qreal fill = w * qreal(m_level);
        if (fill > 0.5) {
            QPainterPath clip;
            clip.addRoundedRect(QRectF(track.left(), track.top(), fill, track.height()), 2, 2);
            p.setClipPath(clip);
            p.fillRect(QRectF(track.left(), track.top(), xGreen, track.height()), t.running);
            p.fillRect(QRectF(track.left() + xGreen, track.top(), xAmber - xGreen, track.height()), t.warn);
            p.fillRect(QRectF(track.left() + xAmber, track.top(), w - xAmber, track.height()), t.err);
            p.setClipping(false);
        }
        if (m_peak > 0.01f) {
            const qreal x = track.left() + std::min(w - 1.5, w * qreal(m_peak));
            p.fillRect(QRectF(x, track.top(), 1.5, track.height()), t.ink60);
        }
    }

private:
    // Linear peak → 0..1 along the bar (-60 dB … 0 dB).
    static float position(float linear)
    {
        if (linear <= 0.001f) return 0.f;
        const float db = 20.f * std::log10(linear);
        return std::clamp((db + 60.f) / 60.f, 0.f, 1.f);
    }

    float m_level = 0.f;
    float m_peak = 0.f;
    int   m_peakHold = 0;
    bool  m_clipped = false;
    bool  m_live = true;
};

// The channel number, and the arm switch: filled = this channel is recorded.
// Amber while setting up, red while the take is rolling.
class RecorderArmButton : public QAbstractButton {
public:
    explicit RecorderArmButton(int number, QWidget *parent = nullptr)
        : QAbstractButton(parent), m_number(number)
    {
        setCheckable(true);
        setFixedSize(38, 24);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setAccessibleName(QStringLiteral("Record channel %1").arg(number));
        setToolTip(QStringLiteral("Record channel %1").arg(number));
    }

    void setRolling(bool rolling)
    {
        if (m_rolling == rolling) return;
        m_rolling = rolling;
        update();
    }

protected:
    void enterEvent(QEnterEvent *) override { update(); }
    void leaveEvent(QEvent *) override { update(); }

    void paintEvent(QPaintEvent *) override
    {
        const auto &t = Theme::tokens();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const bool hover = underMouse() && isEnabled();
        QColor fill = Qt::transparent, border = t.outline, ink = t.ink40;
        if (isChecked()) {
            fill = m_rolling ? t.err : (hover ? t.accentHover : t.accent);
            border = fill;
            ink = t.inkOnAccent;
        } else if (hover) {
            border = t.ink60;
            ink = t.ink60;
        }
        p.setPen(QPen(border, 1));
        p.setBrush(fill);
        p.drawRoundedRect(r, 3, 3);
        if (hasFocus()) {
            p.setPen(QPen(t.outlineFocus, 2));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
        }
        QFont f = font();
        f.setPixelSize(12);
        f.setWeight(isChecked() ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        p.setPen(ink);
        p.drawText(rect(), Qt::AlignCenter, QString::number(m_number));
    }

private:
    int  m_number = 0;
    bool m_rolling = false;
};

// The big Record / Stop button. Quiet outline with a red dot when it's ready,
// solid red with a stop square while the take is rolling.
class RecorderRecordButton : public QAbstractButton {
public:
    enum class Mode { Ready, Rolling, Busy };

    explicit RecorderRecordButton(QWidget *parent = nullptr) : QAbstractButton(parent)
    {
        setMinimumSize(176, 64);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
    }

    void setMode(Mode mode)
    {
        if (m_mode == mode) return;
        m_mode = mode;
        update();
    }
    Mode mode() const { return m_mode; }

    QSize sizeHint() const override { return {176, 64}; }

protected:
    void enterEvent(QEnterEvent *) override { update(); }
    void leaveEvent(QEvent *) override { update(); }

    void paintEvent(QPaintEvent *) override
    {
        const auto &t = Theme::tokens();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const bool on = isEnabled() && m_mode != Mode::Busy;
        const bool hover = on && underMouse();
        const bool rolling = m_mode == Mode::Rolling;

        QColor fill = t.bgInteractive, border = t.err, ink = t.ink100, mark = t.err;
        if (rolling) {
            fill = hover ? t.err.lighter(112) : t.err;
            border = fill;
            ink = t.inkOnAccent;
            mark = t.inkOnAccent;
        } else if (!on) {
            fill = t.bgPanel;
            border = t.divider;
            ink = t.ink40;
            mark = t.ink40;
        } else if (hover) {
            fill = t.bgRowHover;
        }
        if (isDown() && on) fill = fill.darker(112);

        p.setPen(QPen(border, rolling || !on ? 1 : 1.5));
        p.setBrush(fill);
        p.drawRoundedRect(r, 6, 6);
        // Keyboard focus: a quiet inner ring, so the red outline (ready) and
        // the red fill (rolling) still say what the button will do.
        if (hasFocus() && on) {
            QColor ring = rolling ? t.inkOnAccent : t.ink60;
            ring.setAlpha(rolling ? 110 : 90);
            p.setPen(QPen(ring, 1));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(3, 3, -3, -3), 4, 4);
        }

        QFont f = font();
        f.setPixelSize(m_mode == Mode::Busy ? 15 : 19);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        const QFontMetrics fm(f);
        const QString label = text();
        const int markW = m_mode == Mode::Busy ? 0 : 16;
        const int gap = markW ? 12 : 0;
        const int total = markW + gap + fm.horizontalAdvance(label);
        qreal x = r.center().x() - total / 2.0;
        const qreal cy = r.center().y();
        p.setPen(Qt::NoPen);
        p.setBrush(mark);
        if (m_mode == Mode::Rolling) p.drawRoundedRect(QRectF(x + 1, cy - 7, 14, 14), 2, 2);
        else if (m_mode == Mode::Ready) p.drawEllipse(QPointF(x + 8, cy), 8, 8);
        x += markW + gap;
        p.setPen(ink);
        p.drawText(QRectF(x, r.top(), fm.horizontalAdvance(label) + 2, r.height()),
                   Qt::AlignVCenter | Qt::AlignLeft, label);
    }

private:
    Mode m_mode = Mode::Ready;
};

} // namespace quewi::ui
