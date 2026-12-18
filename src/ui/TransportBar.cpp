#include "ui/TransportBar.h"

#include "cues/Cue.h"
#include "ui/AnimatedButton.h"
#include "ui/Theme.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QTimer>
#include <QLabel>
#include <QPushButton>
#include <QFontMetrics>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <algorithm>
#include <QSizePolicy>
#include <QStyle>
#include <QVBoxLayout>

namespace quewi::ui {

namespace {
// Blend `a` parts of `c` over `base` — used to build the subtle tinted-dark
// fills for the Fade All / Panic chips so they read as filled, intentional
// buttons instead of invisible-body wireframes.
QColor tintOver(const QColor &base, const QColor &c, float a)
{
    return QColor::fromRgbF(base.redF()   * (1 - a) + c.redF()   * a,
                            base.greenF() * (1 - a) + c.greenF() * a,
                            base.blueF()  * (1 - a) + c.blueF()  * a);
}

// The "keep holding" fill painted over Fade All: a left-to-right amber wash.
class HoldFill : public QWidget {
public:
    explicit HoldFill(QWidget *p) : QWidget(p)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }
    double progress = 0.0;
protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor c = Theme::tokens().warn;
        c.setAlpha(120);
        p.setBrush(c);
        p.setPen(Qt::NoPen);
        p.setClipRect(0, 0, int(width() * progress), height());
        p.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 6, 6);
    }
};
} // namespace

TransportBar::TransportBar(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("transportBar"));
    // Bumped from 96 to 120: the original min-height + 12-px T/B
    // contentsMargins + Qt's default QPushButton padding/border was
    // squeezing the Pause / Fade All / Panic buttons just enough that
    // the top edge of their rounded corner painted outside the
    // allotted rect on Windows DPI scales — visually clipping the
    // top of the buttons. The extra 24 px gives the AnimatedButton
    // painter (which inset-adjusts by 1 px on the bottom-right for
    // antialiasing) breathing room without floating the bar away
    // from the content above it.
    setMinimumHeight(120);

    // Top row (only with 2+ cue lists): the per-list GO strip, full width.
    // Below it, the usual NEXT + buttons row.
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    m_listRow = new QWidget(this);
    m_listRow->setObjectName(QStringLiteral("listGoRow"));
    auto *rowLayout = new QHBoxLayout(m_listRow);
    rowLayout->setContentsMargins(20, 10, 20, 0);
    m_listRow->hide();
    root->addWidget(m_listRow);
    auto *layout = new QHBoxLayout();
    root->addLayout(layout, 1);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(16);

    // Left: NEXT label stack
    auto *nextStack = new QVBoxLayout();
    nextStack->setSpacing(2);
    nextStack->setContentsMargins(0, 0, 0, 0);

    auto *nextHeader = new QLabel(tr("NEXT"), this);
    nextHeader->setObjectName(QStringLiteral("nextHeader"));
    nextStack->addWidget(nextHeader);

    m_nextLabel = new QLabel(tr("—"), this);
    m_nextLabel->setObjectName(QStringLiteral("nextLabel"));
    m_nextLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_nextLabel->setMinimumWidth(80);
    nextStack->addWidget(m_nextLabel);

    // Per-list GO buttons live under NEXT, in a scroller that asks for no
    // width at all: the strip clips/scrolls instead of widening the window.
    m_listStrip = new QScrollArea(this);
    m_listStrip->setObjectName(QStringLiteral("listGoStrip"));
    m_listStrip->setFrameShape(QFrame::NoFrame);
    m_listStrip->setWidgetResizable(true);
    m_listStrip->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_listStrip->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_listStrip->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_listStrip->setFixedHeight(34);
    m_listStrip->setStyleSheet(QStringLiteral("QScrollArea{background:transparent;}"));
    m_listStrip->viewport()->setAutoFillBackground(false);
    m_listInner = new QWidget();
    m_listInner->setAutoFillBackground(false);
    m_listLayout = new QHBoxLayout(m_listInner);
    m_listLayout->setContentsMargins(0, 0, 0, 0);
    m_listLayout->setSpacing(6);
    m_listLayout->addStretch(1);
    {
        // Compact green chips like the hero GO, a notch down in size. Styled
        // here (theme tokens) so the list-GO look stays with its widget.
        const auto &t = Theme::tokens();
        m_listInner->setStyleSheet(QStringLiteral(
            "QPushButton#listGoButton{background:%1;color:%2;border:2px solid %1;"
            "border-radius:6px;font-weight:700;padding:0 10px;}"
            "QPushButton#listGoButton:hover{background:%3;border-color:%3;}"
            "QPushButton#listGoButton:pressed{background:%4;border-color:%4;}"
            "QPushButton#listGoButton:disabled,QPushButton#listGoButton[state=\"standby\"]"
            "{background:%5;color:%6;border-color:%7;}")
            .arg(t.running.name(), t.bgDeep.name(), t.accentHover.name(), t.accentSoft.name(),
                 t.bgPanel.name(), t.ink40.name(), t.divider.name()));
    }
    m_listStrip->setWidget(m_listInner);
    rowLayout->addWidget(m_listStrip);

    layout->addLayout(nextStack, 1);

    // Right: action buttons, escalating right-to-left.
    // Order (left → right): Pause, Fade All, Panic, GO.
    // The three secondary buttons are AnimatedButtons — the hover and
    // press states animate over ~140 ms which feels more tactile than
    // QSS' instant pseudo-state switch on a 165 Hz monitor.
    auto *pauseBtn = new AnimatedButton(tr("Pause"), this);
    pauseBtn->setMinimumHeight(44);
    pauseBtn->setBorderRadius(6);
    pauseBtn->setColors(QColor(0x34, 0x30, 0x2C),
                        QColor(0x40, 0x3A, 0x34),
                        QColor(0x2A, 0x28, 0x25),
                        QColor(0xE8, 0xE2, 0xD4));
    m_pause = pauseBtn;

    const auto &tk = Theme::tokens();

    // Fade All — amber. A tinted-dark fill at rest (a real "amber chip", not
    // a wireframe), a subtle lift on hover, and bright amber text + amber
    // border carrying the meaning. Theme-token driven so it follows themes.
    auto *fadeBtn = new AnimatedButton(tr("Fade All"), this);
    fadeBtn->setMinimumHeight(44);
    fadeBtn->setBorderRadius(6);
    fadeBtn->setColors(tintOver(tk.bgPanel, tk.warn, 0.16f),   // rest
                       tintOver(tk.bgPanel, tk.warn, 0.32f),   // hover lift
                       tintOver(tk.bgPanel, tk.warn, 0.10f),   // pressed
                       tk.warnBright);                          // text
    fadeBtn->setBorderColor(tk.warn);
    fadeBtn->setToolTip(tr("Fade every running cue out over 2 seconds"));
    m_fadeAll = fadeBtn;

    // Panic — terracotta. Same chip treatment, slightly more present (it's the
    // danger control), with bright terracotta text + border.
    auto *panicBtn = new AnimatedButton(tr("Panic"), this);
    panicBtn->setMinimumHeight(44);
    panicBtn->setBorderRadius(6);
    panicBtn->setColors(tintOver(tk.bgPanel, tk.err, 0.18f),   // rest
                        tintOver(tk.bgPanel, tk.err, 0.36f),   // hover lift
                        tintOver(tk.bgPanel, tk.err, 0.10f),   // pressed
                        tk.errBright);                          // text
    panicBtn->setBorderColor(tk.err);
    panicBtn->setToolTip(tr("Stop everything immediately"));
    m_panic = panicBtn;

    // DCA GO — the second GO. Fires the Mix (DCA) list against the console,
    // separate from the playback GO so the operator can advance the mix scene
    // and the sound cues independently. Deliberately a different colour (dusty
    // "console" blue, not the playback green) and shorter than the hero GO, so
    // the two are never confused under booth pressure. Disabled until a mix
    // list is loaded and a console is connected.
    m_dcaGo = new QPushButton(tr("DCA GO"), this);
    m_dcaGo->setObjectName(QStringLiteral("dcaGoButton"));
    m_dcaGo->setProperty("state", "disabled");
    m_dcaGo->setEnabled(false);
    m_dcaGo->setMinimumHeight(64);
    m_dcaGo->setToolTip(tr("Connect a console on a Mix (DCA) list to fire DCA cues."));

    // GO Both: sound and lights in one press (Matrix List only). Sits right
    // beside the hero GO; the desk-blue edge says "this one reaches the desk".
    m_goBoth = new QPushButton(tr("GO Both"), this);
    m_goBoth->setObjectName(QStringLiteral("goBothButton"));
    m_goBoth->setProperty("state", "disabled");
    m_goBoth->setEnabled(false);
    m_goBoth->setFocusPolicy(Qt::NoFocus);   // Space stays the plain GO
    m_goBoth->setMinimumHeight(64);
    m_goBoth->hide();

    // ADVANCE — out of a vamp, on from a hold, past a skip (Stage|Tracks'
    // Advance). Only there while a song that has those is playing.
    m_advance = new QPushButton(tr("ADVANCE"), this);
    m_advance->setObjectName(QStringLiteral("advanceButton"));
    m_advance->setProperty("state", "disabled");
    m_advance->setEnabled(false);
    m_advance->setFocusPolicy(Qt::NoFocus);   // Space stays GO
    m_advance->setMinimumHeight(64);
    m_advance->hide();

    m_goButton = new QPushButton(tr("GO"), this);
    m_goButton->setObjectName(QStringLiteral("goButton"));
    // Dynamic property drives QSS state colour: standby (blue) until a
    // cue is queued, ready (green) when one is, disabled when none.
    m_goButton->setProperty("state", "standby");
    // Shortcut handled by the rebindable QAction owned by MainWindow.
    m_goButton->setDefault(true);

    // Explicit AlignVCenter — without it QHBoxLayout's default stretch
    // policy makes the 44-px AnimatedButtons grow to fill the full
    // ~88-px content area, which both looks wrong next to the GO
    // button and re-introduces the top-clip when the painter draws
    // a rounded background bigger than the actual sizeHint.
    layout->addWidget(m_pause,    0, Qt::AlignVCenter);
    layout->addWidget(m_fadeAll,  0, Qt::AlignVCenter);
    layout->addWidget(m_panic,    0, Qt::AlignVCenter);
    layout->addWidget(m_dcaGo,    0, Qt::AlignVCenter);
    layout->addWidget(m_advance,  0, Qt::AlignVCenter);
    layout->addWidget(m_goBoth,   0, Qt::AlignVCenter);
    layout->addWidget(m_goButton, 0, Qt::AlignVCenter);

    connect(m_goButton, &QPushButton::clicked, this, &TransportBar::goPressed);
    connect(m_dcaGo,    &QPushButton::clicked, this, &TransportBar::dcaGoPressed);
    connect(m_goBoth,   &QPushButton::clicked, this, &TransportBar::goBothPressed);
    connect(m_advance,  &QPushButton::clicked, this, &TransportBar::advancePressed);
    connect(m_panic,    &QPushButton::clicked, this, &TransportBar::panicPressed);
    connect(m_pause,    &QPushButton::clicked, this, &TransportBar::pausePressed);
    connect(m_fadeAll,  &QPushButton::clicked, this, [this] {
        // The release that ends a hold must not also be a plain Fade All.
        if (m_holdFired) { m_holdFired = false; return; }
        if (m_fadePaused) emit fadeInPressed();
        else              emit fadeAllPressed();
    });

    m_holdFill = new HoldFill(m_fadeAll);
    m_holdTimer = new QTimer(this);
    m_holdTimer->setSingleShot(true);
    m_holdTimer->setInterval(kHoldMs);
    connect(m_holdTimer, &QTimer::timeout, this, [this] {
        m_holdFired = true;
        stopHold();
        emit fadeAllHeld();
    });
    m_holdTick = new QTimer(this);
    m_holdTick->setInterval(30);
    connect(m_holdTick, &QTimer::timeout, this, &TransportBar::holdTick);
    m_fadeAll->installEventFilter(this);

    m_blinkTimer = new QTimer(this);
    m_blinkTimer->setInterval(500);   // on 0.5 s, off 0.5 s: a calm 1 Hz
    connect(m_blinkTimer, &QTimer::timeout, this, [this] {
        m_blinkLit = !m_blinkLit;
        applyBlinkColors();
    });
}

bool TransportBar::blinking() const { return m_blinkTimer && m_blinkTimer->isActive(); }

void TransportBar::setHoldFadeEnabled(bool on)
{
    m_holdFadeEnabled = on;
    if (!on) stopHold();
    if (m_fadeAll)
        m_fadeAll->setToolTip(m_fadePaused ? tr("Fade the music back in and resume")
                              : on ? tr("Fade every running cue out over 2 seconds. "
                                        "Hold to fade out and pause the music instead.")
                                   : tr("Fade every running cue out over 2 seconds"));
}

void TransportBar::stopHold()
{
    if (m_holdTimer) m_holdTimer->stop();
    if (m_holdTick)  m_holdTick->stop();
    if (m_holdFill)  m_holdFill->hide();
}

void TransportBar::holdTick()
{
    if (auto *f = static_cast<HoldFill *>(m_holdFill)) {
        f->progress = std::min(1.0, m_holdClock.elapsed() / double(kHoldMs));
        f->update();
    }
}

bool TransportBar::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_fadeAll) {
        switch (e->type()) {
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(e);
            m_holdFired = false;
            if (m_holdFadeEnabled && !m_fadePaused && me->button() == Qt::LeftButton) {
                m_holdClock.start();
                m_holdFill->setGeometry(m_fadeAll->rect());
                static_cast<HoldFill *>(m_holdFill)->progress = 0.0;
                m_holdFill->show();
                m_holdFill->raise();
                m_holdTimer->start();
                m_holdTick->start();
            }
            break;
        }
        case QEvent::MouseButtonRelease:
        case QEvent::Hide:
            stopHold();
            break;
        default: break;
        }
    }
    return QWidget::eventFilter(o, e);
}

void TransportBar::setFadePaused(bool fadePaused)
{
    if (m_fadePaused == fadePaused) return;
    m_fadePaused = fadePaused;
    stopHold();
    refreshFadeUi();
}

void TransportBar::refreshFadeUi()
{
    if (!m_pause || !m_fadeAll) return;
    const bool resumeLabel = m_paused || m_fadePaused;
    m_pause->setText(resumeLabel ? tr("Resume") : tr("Pause"));
    m_pause->setToolTip(m_fadePaused ? tr("Fade the music back in and resume")
                        : m_paused  ? tr("Resume everything that was paused")
                                    : tr("Pause all playing sound and video, and any "
                                         "pending waits; press again to resume"));
    m_fadeAll->setText(m_fadePaused ? tr("Fade In") : tr("Fade All"));
    setHoldFadeEnabled(m_holdFadeEnabled);   // refreshes the tooltip
    if (m_fadePaused) {
        m_blinkLit = true;
        m_blinkTimer->start();
    } else {
        m_blinkTimer->stop();
        m_blinkLit = false;
    }
    applyBlinkColors();
}

void TransportBar::applyBlinkColors()
{
    const auto &tk = Theme::tokens();
    auto *pb = static_cast<AnimatedButton *>(m_pause);
    auto *fb = static_cast<AnimatedButton *>(m_fadeAll);
    const bool lit = m_fadePaused && m_blinkLit;
    if (lit) {
        // The lit half of the pulse: both buttons wash amber.
        const QColor bg = tintOver(tk.bgPanel, tk.warn, 0.62f);
        pb->setColors(bg, tintOver(tk.bgPanel, tk.warn, 0.75f), tintOver(tk.bgPanel, tk.warn, 0.5f),
                      tk.warnBright);
        pb->setBorderColor(tk.warnBright);
        fb->setColors(bg, tintOver(tk.bgPanel, tk.warn, 0.75f), tintOver(tk.bgPanel, tk.warn, 0.5f),
                      tk.warnBright);
        fb->setBorderColor(tk.warnBright);
    } else {
        pb->setColors(QColor(0x34, 0x30, 0x2C), QColor(0x40, 0x3A, 0x34),
                      QColor(0x2A, 0x28, 0x25), QColor(0xE8, 0xE2, 0xD4));
        pb->setBorderColor(m_fadePaused ? tk.warn : QColor(0x4A, 0x44, 0x3D));
        fb->setColors(tintOver(tk.bgPanel, tk.warn, 0.16f), tintOver(tk.bgPanel, tk.warn, 0.32f),
                      tintOver(tk.bgPanel, tk.warn, 0.10f), tk.warnBright);
        fb->setBorderColor(tk.warn);
    }
}

void TransportBar::setPaused(bool paused)
{
    if (!m_pause) return;
    m_paused = paused;
    refreshFadeUi();
}

void TransportBar::setDcaGoState(bool ready, const QString &tooltip)
{
    if (!m_dcaGo) return;
    m_dcaGo->setEnabled(ready);
    const char *state = ready ? "ready" : "disabled";
    if (m_dcaGo->property("state").toString() != QLatin1String(state)) {
        m_dcaGo->setProperty("state", state);
        // Re-polish so the QSS attribute selector repaints the fill.
        m_dcaGo->style()->unpolish(m_dcaGo);
        m_dcaGo->style()->polish(m_dcaGo);
    }
    m_dcaGo->setToolTip(tooltip);
}

void TransportBar::setGoBothState(bool visible, bool ready, const QString &tooltip)
{
    if (!m_goBoth) return;
    m_goBothWanted = visible;
    m_goBoth->setVisible(visible && !m_hidden[int(Button::GoBoth)]);
    m_goBoth->setEnabled(visible && ready);
    const char *state = (visible && ready) ? "ready" : "disabled";
    if (m_goBoth->property("state").toString() != QLatin1String(state)) {
        m_goBoth->setProperty("state", state);
        m_goBoth->style()->unpolish(m_goBoth);
        m_goBoth->style()->polish(m_goBoth);
    }
    m_goBoth->setToolTip(tooltip);
}

void TransportBar::setAdvanceState(bool visible, bool ready, const QString &text, const QString &tooltip)
{
    if (!m_advance) return;
    m_advanceWanted = visible;
    m_advance->setVisible(visible && !m_hidden[int(Button::Advance)]);
    m_advance->setEnabled(visible && ready);
    m_advance->setText(text.isEmpty() ? tr("ADVANCE") : tr("ADVANCE") + QLatin1Char('\n') + text);
    const char *state = (visible && ready) ? "ready" : "disabled";
    if (m_advance->property("state").toString() != QLatin1String(state)) {
        m_advance->setProperty("state", state);
        m_advance->style()->unpolish(m_advance);
        m_advance->style()->polish(m_advance);
    }
    m_advance->setToolTip(tooltip);
}

TransportBar::~TransportBar() = default;

QList<TransportBar::Button> TransportBar::allButtons()
{
    return { Button::Go, Button::DcaGo, Button::GoBoth, Button::Advance,
             Button::Pause, Button::FadeAll, Button::Panic };
}

QString TransportBar::settingsKey(Button b)
{
    switch (b) {
    case Button::Go:      return QStringLiteral("transport/showGo");
    case Button::DcaGo:   return QStringLiteral("transport/showDcaGo");
    case Button::GoBoth:  return QStringLiteral("transport/showGoBoth");
    case Button::Advance: return QStringLiteral("transport/showAdvance");
    case Button::Pause:   return QStringLiteral("transport/showPause");
    case Button::FadeAll: return QStringLiteral("transport/showFadeAll");
    case Button::Panic:   return QStringLiteral("transport/showPanic");
    }
    return {};
}

QString TransportBar::listGoSettingsKey() { return QStringLiteral("transport/listGoButtons"); }

QPushButton *TransportBar::buttonWidget(Button b) const
{
    switch (b) {
    case Button::Go:      return m_goButton;
    case Button::DcaGo:   return m_dcaGo;
    case Button::GoBoth:  return m_goBoth;
    case Button::Advance: return m_advance;
    case Button::Pause:   return m_pause;
    case Button::FadeAll: return m_fadeAll;
    case Button::Panic:   return m_panic;
    }
    return nullptr;
}

void TransportBar::setButtonShown(Button b, bool shown)
{
    m_hidden[int(b)] = !shown;
    applyVisibility();
}

bool TransportBar::buttonShown(Button b) const { return !m_hidden[int(b)]; }

void TransportBar::applyVisibility()
{
    for (Button b : allButtons()) {
        auto *w = buttonWidget(b);
        if (!w) continue;
        bool want = !m_hidden[int(b)];
        if (b == Button::GoBoth)  want = want && m_goBothWanted;
        if (b == Button::Advance) want = want && m_advanceWanted;
        w->setVisible(want);
    }
}

void TransportBar::restyle(QPushButton *b, const char *state)
{
    if (b->property("state").toString() == QLatin1String(state)) return;
    b->setProperty("state", state);
    b->style()->unpolish(b);
    b->style()->polish(b);
}

void TransportBar::updateListGoVisibility()
{
    if (m_listRow) m_listRow->setVisible(m_listGoEnabled && m_lists.size() >= 2);
}

void TransportBar::setListGoEnabled(bool on)
{
    m_listGoEnabled = on;
    updateListGoVisibility();
}

QPushButton *TransportBar::listGoButton(const QString &id) const
{
    if (!m_listInner) return nullptr;
    for (auto *b : m_listInner->findChildren<QPushButton *>(QString(), Qt::FindDirectChildrenOnly))
        if (b->property("listId").toString() == id) return b;
    return nullptr;
}

void TransportBar::setListGoButtons(const QList<ListGo> &lists)
{
    m_lists = lists;
    // Rebuild: delete the old buttons (never the trailing stretch).
    const auto old = m_listInner->findChildren<QPushButton *>(QString(), Qt::FindDirectChildrenOnly);
    for (auto *b : old) { m_listLayout->removeWidget(b); b->deleteLater(); }
    int at = 0;
    for (const auto &l : lists) {
        auto *b = new QPushButton(m_listInner);
        b->setObjectName(QStringLiteral("listGoButton"));
        b->setProperty("listId", l.id);
        b->setProperty("listName", l.name);
        b->setFocusPolicy(Qt::NoFocus);          // Space stays the plain GO
        b->setFixedHeight(30);
        const QFontMetrics fm(b->font());
        // "GO · name", elided so one long name can't take the whole strip.
        const QString full = tr("GO · %1").arg(l.name);
        constexpr int kMaxText = 150;
        b->setText(fm.elidedText(full, Qt::ElideRight, kMaxText));
        b->setFixedWidth(std::min(fm.horizontalAdvance(b->text()), kMaxText) + 28);
        b->setToolTip(l.tooltip);
        b->setProperty("state", l.ready ? "ready" : "standby");
        const QString id = l.id;
        connect(b, &QPushButton::clicked, this, [this, id] { emit listGoPressed(id); });
        m_listLayout->insertWidget(at++, b);
    }
    updateListGoVisibility();
}

void TransportBar::setListGoState(const QString &id, bool ready, const QString &tooltip)
{
    for (auto &l : m_lists)
        if (l.id == id) { l.ready = ready; l.tooltip = tooltip; }
    if (auto *b = listGoButton(id)) {
        // Always clickable (a click on an empty list just says so): the state
        // may lag a cue added from outside, and a dead button mid-show is worse.
        b->setToolTip(tooltip);
        restyle(b, ready ? "ready" : "standby");
    }
}

void TransportBar::setNextCue(cues::Cue *cue)
{
    m_nextCue = cue;
    const char *state = cue ? "ready" : "standby";
    if (m_goButton->property("state").toString() != QLatin1String(state)) {
        m_goButton->setProperty("state", state);
        // Re-polish so the QSS attribute selector picks up the change.
        m_goButton->style()->unpolish(m_goButton);
        m_goButton->style()->polish(m_goButton);
    }
    if (!cue) {
        m_nextText = tr("—");
    } else {
        const auto numStr = QString::number(cue->number(), 'f', 2);
        const auto name = cue->name().isEmpty() ? cue->typeName() : cue->name();
        m_nextText = QStringLiteral("%1   %2").arg(numStr, name);
    }
    elideNext();
}

void TransportBar::elideNext()
{
    if (!m_nextLabel) return;
    const QString shown = m_nextLabel->fontMetrics().elidedText(
        m_nextText, Qt::ElideRight, std::max(0, m_nextLabel->width()));
    m_nextLabel->setText(shown);
    m_nextLabel->setToolTip(shown == m_nextText ? QString() : m_nextText);
}

void TransportBar::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    elideNext();
}

} // namespace quewi::ui
