#include "ui/NameChip.h"

#include "ui/Theme.h"

#include <QEnterEvent>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPen>

#include <algorithm>

namespace quewi::ui {

namespace {

constexpr int kHeight = 22;
constexpr int kPadLeft = 8;
constexpr int kPadRight = 9;
constexpr int kDot = 8;
constexpr int kDotGap = 7;
constexpr int kMaxWidth = 340;     // a status bar has other things to say

QFont nameFont(const QFont &base)
{
    QFont f = base;
    f.setWeight(QFont::DemiBold);
    return f;
}

} // namespace

NameChip::NameChip(QWidget *parent)
    : QWidget(parent)
    , m_color(Theme::tokens().ink40)
{
    setObjectName(QStringLiteral("nameChip"));
    setFixedHeight(kHeight);
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setAttribute(Qt::WA_Hover, true);
    setName(QString());
}

QString NameChip::shownName() const
{
    return m_name.isEmpty() ? tr("This computer") : m_name;
}

QString NameChip::sessionSuffix() const
{
    return m_session.isEmpty() ? QString() : QStringLiteral(" · ") + m_session;
}

QString NameChip::text() const
{
    return shownName() + sessionSuffix();
}

void NameChip::setName(const QString &name)
{
    m_name = name.trimmed();
    setToolTip(m_name.isEmpty()
                   ? tr("This computer has no name yet. Others in a shared show see its name here.")
                   : tr("This computer is %1. Others in a shared show see this name.").arg(m_name));
    setAccessibleName(text());
    updateGeometry();
    update();
}

void NameChip::setColor(const QColor &color)
{
    m_color = color.isValid() ? color : Theme::tokens().ink40;
    update();
}

void NameChip::setSessionText(const QString &text)
{
    QString t = text.trimmed();
    // "· Hosting" and "Hosting" mean the same thing to the caller.
    while (t.startsWith(QChar(0x00B7)))
        t = t.mid(1).trimmed();
    m_session = t;
    setAccessibleName(this->text());
    updateGeometry();
    update();
}

QSize NameChip::sizeHint() const
{
    const QFontMetrics name(nameFont(font()));
    const QFontMetrics rest(font());
    const int w = kPadLeft + kDot + kDotGap + name.horizontalAdvance(shownName())
                  + rest.horizontalAdvance(sessionSuffix()) + kPadRight;
    return {std::min(w, kMaxWidth), kHeight};
}

QSize NameChip::minimumSizeHint() const
{
    const QFontMetrics name(nameFont(font()));
    return {kPadLeft + kDot + kDotGap + name.horizontalAdvance(QStringLiteral("…")) + kPadRight, kHeight};
}

void NameChip::paintEvent(QPaintEvent *)
{
    const auto &tk = Theme::tokens();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    // Quiet at rest (it lives in the status bar); a soft fill says "button"
    // only when the mouse or the keyboard is on it.
    const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (m_down || m_hover) {
        p.setPen(Qt::NoPen);
        p.setBrush(m_down ? tk.bgRowSelected : tk.bgInteractive);
        p.drawRoundedRect(box, 3, 3);
    }
    if (hasFocus()) {
        p.setPen(QPen(tk.outlineFocus, 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(box, 3, 3);
    }

    p.setPen(Qt::NoPen);
    p.setBrush(m_color);
    p.drawEllipse(QRectF(kPadLeft, (height() - kDot) / 2.0, kDot, kDot));

    // The name keeps its room; the session text gives way first.
    const QFont bold = nameFont(font());
    const QFontMetrics nameFm(bold);
    const QFontMetrics restFm(font());
    int x = kPadLeft + kDot + kDotGap;
    int room = width() - x - kPadRight;
    if (room <= 0) return;

    const QString name = nameFm.elidedText(shownName(), Qt::ElideRight, room);
    p.setFont(bold);
    p.setPen(isEnabled() ? tk.ink100 : tk.ink40);
    p.drawText(QRect(x, 0, room, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, name);
    const int used = nameFm.horizontalAdvance(name);
    x += used;
    room -= used;

    const QString suffix = sessionSuffix();
    if (suffix.isEmpty() || room < restFm.horizontalAdvance(QStringLiteral(" · …"))) return;
    p.setFont(font());
    p.setPen(isEnabled() ? tk.ink60 : tk.ink40);
    p.drawText(QRect(x, 0, room, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine,
               restFm.elidedText(suffix, Qt::ElideRight, room));
}

void NameChip::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_down = true;
    update();
}

void NameChip::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    const bool was = m_down;
    m_down = false;
    update();
    if (was && rect().contains(event->position().toPoint())) emit clicked();
}

void NameChip::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        emit clicked();
        return;
    }
    QWidget::keyPressEvent(event);
}

void NameChip::enterEvent(QEnterEvent *event)
{
    m_hover = true;
    update();
    QWidget::enterEvent(event);
}

void NameChip::leaveEvent(QEvent *event)
{
    m_hover = false;
    m_down = false;
    update();
    QWidget::leaveEvent(event);
}

void NameChip::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) updateGeometry();
    QWidget::changeEvent(event);
}

} // namespace quewi::ui
