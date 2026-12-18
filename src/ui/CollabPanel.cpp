#include "ui/CollabPanel.h"

#include "ui/ShareListsEditor.h"
#include "ui/Theme.h"

#include <QByteArray>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QStringList>
#include <QVBoxLayout>

#include <algorithm>

namespace quewi::ui {

namespace {

// A one-line label that shortens with "…" instead of forcing the dock wider
// (people's computer names and cue names are as long as they like).
class ElidedLabel : public QLabel {
public:
    using QLabel::QLabel;
    QSize minimumSizeHint() const override
    {
        return {fontMetrics().horizontalAdvance(QStringLiteral("…")) + 2,
                QLabel::minimumSizeHint().height()};
    }
protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setFont(font());
        p.setPen(palette().color(foregroundRole()));
        const QRect r = contentsRect();
        p.drawText(r, int(alignment()) | Qt::TextSingleLine,
                   fontMetrics().elidedText(text(), Qt::ElideRight, r.width()));
    }
};

// a over b, by t (0 = all b, 1 = all a). For tinted fills that stay opaque.
QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor(int(a.red()   * t + b.red()   * (1 - t)),
                  int(a.green() * t + b.green() * (1 - t)),
                  int(a.blue()  * t + b.blue()  * (1 - t)));
}

QLabel *sectionHeader(const QString &text, QWidget *parent)
{
    auto *l = new QLabel(text, parent);
    l->setStyleSheet(QStringLiteral("color:%1; font-size:11px; font-weight:700; letter-spacing:1px;")
                         .arg(Theme::tokens().ink60.name()));
    return l;
}

// One line of the "On the host" block: a quiet caption over the value, with
// a colour bar down the side (blue = standing by, green = playing — the same
// colours the GO button and the cue list use).
QString valueStyle(const QColor &bar, const QColor &ink, bool strong)
{
    return QStringLiteral("border-left:3px solid %1; padding:2px 0 2px 9px; color:%2;"
                          "font-size:14px; font-weight:%3;")
        .arg(bar.name(), ink.name(), strong ? QStringLiteral("600") : QStringLiteral("400"));
}

} // namespace

QColor CollabPanel::colorFor(const QUuid &id)
{
    if (id.isNull()) return Theme::tokens().ink40;
    // FNV-1a over the id's bytes: the same answer on every computer and
    // every run (qHash is free to differ), so Sam is the same colour on
    // everyone's screen.
    const QByteArray bytes = id.toRfc4122();
    quint32 h = 2166136261u;
    for (const char c : bytes) {
        h ^= quint8(c);
        h *= 16777619u;
    }
    // Stir the bits (murmur3's finaliser) so ids that differ in a few bytes
    // don't land on neighbouring colours.
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    // 36 hues, 10° apart, in three weights. Soft enough to sit in the warm
    // dark theme, light enough to read as a dot on a dark row.
    static constexpr int kSat[3]   = {110, 150, 95};
    static constexpr int kLight[3] = {165, 140, 190};
    const int hue = int(h % 36u) * 10;
    const int tone = int((h / 36u) % 3u);
    return QColor::fromHsl(hue, kSat[tone], kLight[tone]);
}

CollabPanel::CollabPanel(QWidget *parent)
    : QWidget(parent)
{
    const auto &tk = Theme::tokens();
    setObjectName(QStringLiteral("collabPanel"));
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(200);
    setStyleSheet(QStringLiteral(
        "QWidget#collabPanel, QWidget#collabPeopleBox, QWidget#collabHostBlock, QWidget#collabRolesBlock { background:%1; }"
        "QScrollArea#collabPeopleScroll { background:%1; border:none; }"
        "QScrollArea#collabPeopleScroll > QWidget { background:%1; }"
        "QWidget#collabPersonRow { background:%2; border-radius:4px; }")
        .arg(tk.bgPanel.name(), tk.bgRow.name()));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(10);

    m_session = new ElidedLabel(this);
    m_session->setObjectName(QStringLiteral("collabSession"));
    m_session->setStyleSheet(QStringLiteral("font-size:14px; font-weight:600;"));
    root->addWidget(m_session);

    // Read-only banner: amber, the app's "careful" colour — not an error.
    m_banner = new QLabel(this);
    m_banner->setObjectName(QStringLiteral("collabReadOnly"));
    m_banner->setWordWrap(true);
    m_banner->setTextFormat(Qt::RichText);
    m_banner->setStyleSheet(QStringLiteral(
        "background:%1; color:%2; border:1px solid %3; border-radius:4px; padding:8px 10px;")
        .arg(mix(tk.warn, tk.bgPanel, 0.16).name(), tk.ink100.name(),
             mix(tk.warn, tk.bgPanel, 0.55).name()));
    m_banner->hide();
    root->addWidget(m_banner);

    // ── On the host (guests only) ────────────────────────────────────
    m_hostBlock = new QWidget(this);
    m_hostBlock->setObjectName(QStringLiteral("collabHostBlock"));
    auto *hb = new QVBoxLayout(m_hostBlock);
    hb->setContentsMargins(0, 2, 0, 2);
    hb->setSpacing(4);
    const QString caption = QStringLiteral("color:%1; font-size:11px;").arg(tk.ink40.name());
    hb->addWidget(sectionHeader(tr("ON THE HOST"), m_hostBlock));
    hb->addSpacing(2);
    auto *standbyCap = new QLabel(tr("Standing by"), m_hostBlock);
    standbyCap->setStyleSheet(caption);
    hb->addWidget(standbyCap);
    m_standby = new ElidedLabel(m_hostBlock);
    m_standby->setObjectName(QStringLiteral("collabStandby"));
    hb->addWidget(m_standby);
    hb->addSpacing(4);
    auto *playingCap = new QLabel(tr("Playing"), m_hostBlock);
    playingCap->setStyleSheet(caption);
    hb->addWidget(playingCap);
    // One line per playing cue, each shortened on its own.
    m_playing = new QWidget(m_hostBlock);
    m_playing->setObjectName(QStringLiteral("collabPlaying"));
    m_playing->setAttribute(Qt::WA_StyledBackground, true);
    m_playingLayout = new QVBoxLayout(m_playing);
    m_playingLayout->setContentsMargins(12, 2, 0, 2);
    m_playingLayout->setSpacing(2);
    hb->addWidget(m_playing);
    m_goNote = new QLabel(tr("You can GO and Panic from here."), m_hostBlock);
    m_goNote->setObjectName(QStringLiteral("collabGoNote"));
    m_goNote->setWordWrap(true);
    m_goNote->setStyleSheet(QStringLiteral("color:%1; font-size:12px; padding-top:4px;")
                                .arg(tk.ink60.name()));
    m_goNote->hide();
    hb->addWidget(m_goNote);
    m_hostBlock->hide();
    root->addWidget(m_hostBlock);

    // ── Who plays what (host and guests) ─────────────────────────────
    m_rolesBlock = new QWidget(this);
    m_rolesBlock->setObjectName(QStringLiteral("collabRolesBlock"));
    auto *rb = new QVBoxLayout(m_rolesBlock);
    rb->setContentsMargins(0, 0, 0, 0);
    rb->setSpacing(4);
    rb->addWidget(sectionHeader(tr("WHO PLAYS WHAT"), m_rolesBlock));
    m_roles = new QLabel(m_rolesBlock);
    m_roles->setObjectName(QStringLiteral("collabRolesLine"));
    m_roles->setWordWrap(true);
    m_roles->setTextFormat(Qt::PlainText);
    m_roles->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(tk.ink60.name()));
    rb->addWidget(m_roles);
    m_rolesBlock->hide();
    root->addWidget(m_rolesBlock);

    // ── Shared with guests (host only, Part 3) ───────────────────────
    m_shareBlock = new QWidget(this);
    m_shareBlock->setObjectName(QStringLiteral("collabShareBlock"));
    auto *sb = new QVBoxLayout(m_shareBlock);
    sb->setContentsMargins(0, 0, 0, 0);
    sb->setSpacing(4);
    sb->addWidget(sectionHeader(tr("SHARED WITH GUESTS"), m_shareBlock));
    m_share = new ShareListsEditor(m_shareBlock);
    sb->addWidget(m_share);
    m_shareBlock->hide();
    root->addWidget(m_shareBlock);

    // ── People ───────────────────────────────────────────────────────
    m_peopleHeader = sectionHeader(tr("PEOPLE"), this);
    m_peopleHeader->setObjectName(QStringLiteral("collabPeopleHeader"));
    root->addWidget(m_peopleHeader);

    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("collabPeopleScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_peopleBox = new QWidget(scroll);
    m_peopleBox->setObjectName(QStringLiteral("collabPeopleBox"));
    m_peopleLayout = new QVBoxLayout(m_peopleBox);
    m_peopleLayout->setContentsMargins(0, 0, 0, 0);
    m_peopleLayout->setSpacing(4);
    m_peopleLayout->addStretch(1);
    scroll->setWidget(m_peopleBox);
    root->addWidget(scroll, 1);

    m_leave = new QPushButton(tr("Leave"), this);
    m_leave->setObjectName(QStringLiteral("collabLeave"));
    m_leave->setAutoDefault(false);
    root->addWidget(m_leave);
    connect(m_leave, &QPushButton::clicked, this, &CollabPanel::leaveRequested);
}

void CollabPanel::setSessionLine(const QString &line)
{
    m_session->setText(line);
    m_session->setToolTip(line);
}

void CollabPanel::setRolesLine(const QString &line)
{
    m_rolesText = line.trimmed();
    // Break between roles, not inside "Brave Otter": the spaces within each
    // part become non-breaking, the ones after a "·" stay ordinary.
    QStringList parts = m_rolesText.split(QStringLiteral(" · "), Qt::SkipEmptyParts);
    for (QString &part : parts) part.replace(QLatin1Char(' '), QChar(0x00A0));
    m_roles->setText(parts.join(QStringLiteral(" · ")));
    m_roles->setToolTip(m_rolesText);
    m_rolesBlock->setVisible(!m_rolesText.isEmpty());
}

void CollabPanel::setLeaveText(const QString &text)
{
    m_leave->setText(text);
}

void CollabPanel::setPeople(const QVector<collab::Person> &people, const CueLabel &cueLabel)
{
    const auto &tk = Theme::tokens();

    // Rebuild: a session is a handful of people.
    while (m_peopleLayout->count() > 1) {
        QLayoutItem *item = m_peopleLayout->takeAt(0);
        if (QWidget *w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }

    // The host first, then everyone in the order given.
    QVector<collab::Person> ordered = people;
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const collab::Person &a, const collab::Person &b) { return a.host && !b.host; });

    int at = 0;
    for (const collab::Person &person : ordered) {
        auto *row = new QWidget(m_peopleBox);
        row->setObjectName(QStringLiteral("collabPersonRow"));
        row->setAttribute(Qt::WA_StyledBackground, true);
        row->setProperty("personId", person.id);
        auto *lay = new QVBoxLayout(row);
        lay->setContentsMargins(10, 7, 10, 7);
        lay->setSpacing(1);

        auto *top = new QHBoxLayout;
        top->setSpacing(10);
        const QColor colour = colorFor(person.id);
        auto *dot = new QLabel(row);
        dot->setObjectName(QStringLiteral("collabPersonDot"));
        dot->setFixedSize(10, 10);
        dot->setProperty("dotColor", colour);
        dot->setStyleSheet(QStringLiteral("background:%1; border-radius:5px;").arg(colour.name()));
        top->addWidget(dot, 0, Qt::AlignVCenter);

        const QString shownName = person.name.trimmed().isEmpty() ? tr("Someone") : person.name.trimmed();
        auto *name = new ElidedLabel(shownName, row);
        name->setObjectName(QStringLiteral("collabPersonName"));
        name->setToolTip(shownName);
        name->setStyleSheet(QStringLiteral("font-weight:600;"));
        name->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        top->addWidget(name, 1);
        if (person.host) {
            auto *tag = new QLabel(tr("HOST"), row);
            tag->setObjectName(QStringLiteral("collabPersonHost"));
            tag->setStyleSheet(QStringLiteral("color:%1; font-size:10px; font-weight:700; letter-spacing:1px;")
                                   .arg(tk.ink40.name()));
            top->addWidget(tag, 0, Qt::AlignVCenter);
        }
        lay->addLayout(top);

        // The cue they're on, under the name, lined up with it.
        QString onCue;
        if (!person.cue.isNull() && cueLabel) onCue = cueLabel(person.cue).trimmed();
        if (!onCue.isEmpty()) {
            auto *cue = new ElidedLabel(onCue, row);
            cue->setObjectName(QStringLiteral("collabPersonCue"));
            cue->setToolTip(onCue);
            cue->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(tk.ink60.name()));
            cue->setContentsMargins(20, 0, 0, 0);
            lay->addWidget(cue);
        }

        m_peopleLayout->insertWidget(at++, row);
    }

    m_peopleHeader->setText(ordered.size() > 1 ? tr("PEOPLE · %1").arg(ordered.size()) : tr("PEOPLE"));
}

void CollabPanel::setHostState(const collab::HostState &state, const CueLabel &cueLabel)
{
    const auto &tk = Theme::tokens();
    const auto label = [&](const QUuid &id) {
        QString s = cueLabel ? cueLabel(id).trimmed() : QString();
        return s.isEmpty() ? tr("A cue") : s;
    };

    // Standby.
    if (state.standby.isNull()) {
        m_standby->setText(tr("Nothing standing by"));
        m_standby->setStyleSheet(valueStyle(tk.divider, tk.ink40, false));
    } else {
        m_standby->setText(label(state.standby));
        m_standby->setStyleSheet(valueStyle(tk.loaded, tk.ink100, true));
    }
    m_standby->setToolTip(m_standby->text());

    // Playing: up to four lines, then a count — a wall of text is no use
    // at a glance.
    while (QLayoutItem *item = m_playingLayout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }
    const auto addLine = [&](const QString &text, const QColor &ink, bool strong) {
        auto *line = new ElidedLabel(text, m_playing);
        line->setObjectName(QStringLiteral("collabPlayingLine"));
        line->setToolTip(text);
        line->setStyleSheet(QStringLiteral("color:%1; font-size:14px; font-weight:%2;")
                                .arg(ink.name(), strong ? QStringLiteral("600") : QStringLiteral("400")));
        m_playingLayout->addWidget(line);
    };
    constexpr int kShown = 4;
    if (state.playing.isEmpty()) {
        addLine(tr("Nothing playing"), tk.ink40, false);
    } else {
        for (int i = 0; i < state.playing.size() && i < kShown; ++i)
            addLine(label(state.playing[i]), tk.ink100, true);
        if (state.playing.size() > kShown)
            addLine(tr("and %1 more").arg(state.playing.size() - kShown), tk.ink60, false);
    }
    m_playing->setStyleSheet(QStringLiteral("QWidget#collabPlaying { background:%1; border-left:3px solid %2; }")
                                 .arg(tk.bgPanel.name(),
                                      (state.playing.isEmpty() ? tk.divider : tk.running).name()));
    m_playing->setProperty("playingCount", int(state.playing.size()));

    // Read-only: say why, in the host's terms. Locked wins — it's the one
    // the guest can't ask to have switched back on mid-show.
    m_readOnly = state.locked || !state.allowEdit;
    if (state.locked)
        m_banner->setText(tr("<b>Read-only.</b> The host is in Show Mode. You can watch, not edit."));
    else if (!state.allowEdit)
        m_banner->setText(tr("<b>Read-only.</b> The host has turned off guest edits. You can watch, not edit."));
    m_banner->setVisible(m_readOnly);

    m_goNote->setVisible(state.allowGo);
    m_hostBlock->show();
}

void CollabPanel::setShareVisible(bool on)
{
    m_shareBlock->setVisible(on);
}

void CollabPanel::clearHostState()
{
    m_readOnly = false;
    m_banner->hide();
    m_hostBlock->hide();
}

} // namespace quewi::ui
