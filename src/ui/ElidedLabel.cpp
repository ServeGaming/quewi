#include "ui/ElidedLabel.h"

#include <QHelpEvent>
#include <QPainter>
#include <QTextLayout>
#include <QToolTip>

namespace quewi::ui {

ElidedLabel::ElidedLabel(QWidget *parent) : QLabel(parent)
{
    setTextFormat(Qt::PlainText);   // size policy stays QLabel's own
}

ElidedLabel::ElidedLabel(const QString &text, QWidget *parent) : ElidedLabel(parent)
{
    setText(text);
}

void ElidedLabel::setElideMode(Qt::TextElideMode mode)
{
    m_mode = mode;
    update();
}

void ElidedLabel::setMaxLines(int lines)
{
    m_maxLines = qMax(1, lines);
    QSizePolicy sp = sizePolicy();
    sp.setHeightForWidth(m_maxLines > 1);
    sp.setVerticalPolicy(m_maxLines > 1 ? QSizePolicy::Minimum : QSizePolicy::Preferred);
    setSizePolicy(sp);
    updateGeometry();
    update();
}

// Where QLabel itself would put the text, so a label swapped for this one
// doesn't move by a pixel: inside the frame (and a style sheet's padding),
// the margin, and the indent a framed label gets on the side it's aligned to.
QMargins ElidedLabel::frame() const
{
    QMargins m = contentsMargins() + QMargins(margin(), margin(), margin(), margin());
    int in = indent();
    if (in < 0 && frameWidth() > 0) in = fontMetrics().horizontalAdvance(QLatin1Char('x')) / 2 - margin();
    if (in > 0) {
        if (alignment() & Qt::AlignLeft) m.setLeft(m.left() + in);
        if (alignment() & Qt::AlignRight) m.setRight(m.right() + in);
        if (alignment() & Qt::AlignTop) m.setTop(m.top() + in);
        if (alignment() & Qt::AlignBottom) m.setBottom(m.bottom() + in);
    }
    return m;
}

// Never the full text: a long name must not be able to ask for the room.
// (The height is QLabel's own.)
QSize ElidedLabel::sizeHint() const
{
    const QFontMetrics fm = fontMetrics();
    const QMargins m = frame();
    const int w = qMin(fm.horizontalAdvance(text()), fm.averageCharWidth() * 28);
    return { w + m.left() + m.right() + 2, QLabel::sizeHint().height() };
}

QSize ElidedLabel::minimumSizeHint() const
{
    const QFontMetrics fm = fontMetrics();
    const QMargins m = frame();
    const int w = qMin(fm.horizontalAdvance(text()), fm.averageCharWidth() * 4);
    return { w + m.left() + m.right() + 2, QLabel::sizeHint().height() };
}

int ElidedLabel::heightForWidth(int width) const
{
    const QMargins m = frame();
    const int lines = int(linesFor(width - m.left() - m.right()).size());
    return QLabel::sizeHint().height() + (qMax(1, lines) - 1) * fontMetrics().lineSpacing();
}

// The text as the lines that fit `width`: at most m_maxLines, the last one
// elided when there's more.
QStringList ElidedLabel::linesFor(int width, bool *cut) const
{
    if (cut) *cut = false;
    const QString t = text();
    const QFontMetrics fm = fontMetrics();
    if (t.isEmpty() || width <= 0) return { QString() };
    if (m_maxLines <= 1 || fm.horizontalAdvance(t) <= width) {
        const QString e = fm.elidedText(t, m_mode, width);
        if (cut) *cut = e != t;
        return { e };
    }
    QStringList out;
    QTextLayout layout(t, font());
    QTextOption opt;
    opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(opt);
    layout.beginLayout();
    for (;;) {
        QTextLine line = layout.createLine();
        if (!line.isValid()) break;
        line.setLineWidth(width);
        const QString rest = t.mid(line.textStart());
        if (out.size() == m_maxLines - 1) {
            const QString e = fm.elidedText(rest.trimmed(), Qt::ElideRight, width);
            if (cut) *cut = e != rest.trimmed();
            out << e;
            break;
        }
        out << t.mid(line.textStart(), line.textLength()).trimmed();
    }
    layout.endLayout();
    return out;
}

void ElidedLabel::paintEvent(QPaintEvent *event)
{
    QFrame::paintEvent(event);   // border / background from the style sheet
    QPainter p(this);
    p.setFont(font());
    p.setPen(palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, foregroundRole()));
    const QRect r = rect().marginsRemoved(frame());
    const QStringList lines = linesFor(r.width());
    if (lines.size() == 1) {   // exactly as QLabel draws a line
        p.drawText(r, int(alignment()) | Qt::TextSingleLine, lines.first());
        return;
    }
    const int lh = fontMetrics().lineSpacing();
    const int total = lh * int(lines.size());
    int y = r.top();
    if (alignment() & Qt::AlignVCenter) y += qMax(0, (r.height() - total) / 2);
    else if (alignment() & Qt::AlignBottom) y += qMax(0, r.height() - total);
    const int hAlign = int(alignment() & Qt::AlignHorizontal_Mask);
    for (const QString &line : lines) {
        p.drawText(QRect(r.left(), y, r.width(), lh), hAlign | Qt::AlignVCenter | Qt::TextSingleLine, line);
        y += lh;
    }
}

bool ElidedLabel::event(QEvent *event)
{
    // The whole text on hover, when some of it is cut and nobody set a tooltip.
    if (event->type() == QEvent::ToolTip && toolTip().isEmpty()) {
        bool cut = false;
        linesFor(rect().marginsRemoved(frame()).width(), &cut);
        if (cut) {
            QToolTip::showText(static_cast<QHelpEvent *>(event)->globalPos(), text(), this);
            return true;
        }
    }
    return QLabel::event(event);
}

} // namespace quewi::ui
