#include "ui/FlowLayout.h"

#include <QEvent>
#include <QResizeEvent>
#include <QStyle>
#include <QWidget>

namespace quewi::ui {

FlowLayout::FlowLayout(QWidget *parent, int hSpacing, int vSpacing)
    : QLayout(parent), m_hSpace(hSpacing), m_vSpace(vSpacing)
{
    setContentsMargins(0, 0, 0, 0);
}

FlowLayout::~FlowLayout()
{
    while (auto *item = takeAt(0)) delete item;
}

void FlowLayout::addItem(QLayoutItem *item) { m_items.append(item); }
int FlowLayout::count() const { return int(m_items.size()); }
QLayoutItem *FlowLayout::itemAt(int index) const { return m_items.value(index); }

QLayoutItem *FlowLayout::takeAt(int index)
{
    return (index >= 0 && index < m_items.size()) ? m_items.takeAt(index) : nullptr;
}

int FlowLayout::hGap() const
{
    if (m_hSpace >= 0) return m_hSpace;
    if (auto *w = parentWidget())
        return w->style()->pixelMetric(QStyle::PM_LayoutHorizontalSpacing, nullptr, w);
    return 6;
}

int FlowLayout::vGap() const
{
    if (m_vSpace >= 0) return m_vSpace;
    if (auto *w = parentWidget())
        return w->style()->pixelMetric(QStyle::PM_LayoutVerticalSpacing, nullptr, w);
    return 6;
}

int FlowLayout::heightFor(int width) const
{
    return doLayout(QRect(0, 0, width, 0), false);
}

void FlowLayout::setGeometry(const QRect &rect)
{
    QLayout::setGeometry(rect);
    doLayout(rect, true);
}

// One line, like the QHBoxLayout it stands in for.
QSize FlowLayout::sizeHint() const
{
    const QMargins m = contentsMargins();
    int w = 0, h = 0, shown = 0;
    for (auto *item : m_items) {
        if (item->isEmpty()) continue;
        const QSize s = item->sizeHint();
        w += s.width();
        h = qMax(h, s.height());
        ++shown;
    }
    if (shown > 1) w += (shown - 1) * qMax(0, hGap());
    return { w + m.left() + m.right(), h + m.top() + m.bottom() };
}

// No wider than the widest single item: everything else can wrap.
QSize FlowLayout::minimumSize() const
{
    const QMargins m = contentsMargins();
    QSize size;
    for (auto *item : m_items)
        if (!item->isEmpty()) size = size.expandedTo(item->minimumSize());
    return size + QSize(m.left() + m.right(), m.top() + m.bottom());
}

int FlowLayout::doLayout(const QRect &rect, bool apply) const
{
    const QMargins m = contentsMargins();
    const QRect area = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
    const int hg = qMax(0, hGap()), vg = qMax(0, vGap());
    int x = area.x(), y = area.y(), lineHeight = 0;
    for (auto *item : m_items) {
        if (item->isEmpty()) continue;
        QSize s = item->sizeHint();
        if (x > area.x() && x + s.width() > area.right() + 1) {
            x = area.x();
            y += lineHeight + vg;
            lineHeight = 0;
        }
        // Wider than the whole row on its own: give it the row, never more.
        s.setWidth(qMin(s.width(), qMax(1, area.width())));
        if (apply) item->setGeometry(QRect(QPoint(x, y), s));
        x += s.width() + hg;
        lineHeight = qMax(lineHeight, s.height());
    }
    return y + lineHeight - rect.y() + m.bottom();
}

// ── FlowRow ────────────────────────────────────────────────────────────

FlowRow::FlowRow(QWidget *parent) : QWidget(parent), m_layout(new FlowLayout(this))
{
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

void FlowRow::addWidget(QWidget *widget)
{
    m_layout->addWidget(widget);
    fitHeight();
}

// As tall as the items need at this width. The width never depends on the
// height, so this settles in one pass.
void FlowRow::fitHeight()
{
    const int h = m_layout->heightFor(width() > 0 ? width() : m_layout->sizeHint().width());
    if (h > 0 && (minimumHeight() != h || maximumHeight() != h)) setFixedHeight(h);
}

void FlowRow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    fitHeight();
}

bool FlowRow::event(QEvent *event)
{
    // An item was shown, hidden or changed size (a button's text, the font).
    if (event->type() == QEvent::LayoutRequest) fitHeight();
    return QWidget::event(event);
}

} // namespace quewi::ui
