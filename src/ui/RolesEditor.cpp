#include "ui/RolesEditor.h"

#include "ui/CollabPanel.h"
#include "ui/Theme.h"

#include <QBrush>
#include <QColor>
#include <QComboBox>
#include <QEvent>
#include <QGridLayout>
#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>
#include <QVariant>
#include <QVBoxLayout>

namespace quewi::ui {

namespace {

QPixmap dotPixmap(const QColor &c)
{
    QPixmap pm(16, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(QRectF(4, 4, 8, 8));
    return pm;
}

QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor(int(a.red()   * t + b.red()   * (1 - t)),
                  int(a.green() * t + b.green() * (1 - t)),
                  int(a.blue()  * t + b.blue()  * (1 - t)));
}

QString shownName(const QString &name)
{
    const QString n = name.trimmed();
    return n.isEmpty() ? RolesEditor::tr("Someone") : n;
}

// How a role reads in the middle of a sentence.
QString roleInSentence(const QString &role)
{
    if (role == QLatin1String("sound")) return RolesEditor::tr("sound");
    if (role == QLatin1String("video")) return RolesEditor::tr("video");
    return RolesEditor::tr("control");
}

} // namespace

QStringList RolesEditor::roles()
{
    return {QStringLiteral("sound"), QStringLiteral("video"), QStringLiteral("control")};
}

QString RolesEditor::roleTitle(const QString &role)
{
    if (role == QLatin1String("sound")) return tr("Sound");
    if (role == QLatin1String("video")) return tr("Video (picture)");
    if (role == QLatin1String("control")) return tr("Lighting & control");
    return role;
}

RolesEditor::RolesEditor(QWidget *parent)
    : QWidget(parent)
{
    const auto &tk = Theme::tokens();
    setObjectName(QStringLiteral("rolesEditor"));
    // Three menus in a row of their own: a little shorter than the app's
    // usual fields, so the host dialog still fits a laptop screen.
    setStyleSheet(QStringLiteral("QComboBox { padding:2px 8px; } QComboBox:focus { padding:1px 7px; }"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(6);

    auto *grid = new QGridLayout;
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(5);
    grid->setColumnStretch(1, 1);
    int row = 0;
    for (const QString &role : roles()) {
        auto *label = new QLabel(roleTitle(role), this);
        label->setObjectName(QStringLiteral("rolesLabel_") + role);
        grid->addWidget(label, row, 0);

        auto *combo = new QComboBox(this);
        combo->setObjectName(QStringLiteral("rolesCombo_") + role);
        combo->setAccessibleName(roleTitle(role));
        combo->setIconSize(QSize(16, 16));
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(16);
        combo->setFocusPolicy(Qt::StrongFocus);
        combo->installEventFilter(this);      // no changing who plays sound with a stray wheel
        grid->addWidget(combo, row, 1);
        m_combos.insert(role, combo);
        m_assigned.insert(role, QUuid());

        connect(combo, &QComboBox::currentIndexChanged, this, [this, role, combo](int index) {
            if (index < 0) return;
            const QUuid id = combo->itemData(index).toUuid();
            if (m_assigned.value(role) == id) return;
            m_assigned[role] = id;
            refreshNote();
            emit assignmentChanged(role, id);
        });
        ++row;
    }
    root->addLayout(grid);

    m_explain = new QLabel(tr("GO stays on this computer; each cue plays on the computer that has its role."),
                           this);
    QLabel *explain = m_explain;
    explain->setObjectName(QStringLiteral("rolesExplain"));
    explain->setWordWrap(true);
    explain->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(tk.ink40.name()));
    root->addWidget(explain);

    // Only when a role is set to a machine that isn't in the show right now.
    // Amber, the app's "careful" colour — the show still plays.
    m_note = new QLabel(this);
    m_note->setObjectName(QStringLiteral("rolesNote"));
    m_note->setWordWrap(true);
    m_note->setStyleSheet(QStringLiteral(
        "background:%1; color:%2; border:1px solid %3; border-radius:4px; padding:6px 10px; font-size:12px;")
        .arg(mix(tk.warn, tk.bgDeep, 0.14).name(), tk.ink100.name(), mix(tk.warn, tk.bgDeep, 0.5).name()));
    m_note->hide();
    root->addWidget(m_note);

    rebuild();
}

const RolesEditor::Machine *RolesEditor::find(const QUuid &id) const
{
    for (const Machine &m : m_machines)
        if (m.id == id) return &m;
    return nullptr;
}

// "This computer" is always the null id, whatever the host's own id is.
QUuid RolesEditor::normalised(const QUuid &id) const
{
    if (id.isNull()) return {};
    const Machine *m = find(id);
    return (m && m->isHost) ? QUuid() : id;
}

void RolesEditor::setMachines(const QVector<Machine> &machines)
{
    m_machines = machines;
    for (auto it = m_assigned.begin(); it != m_assigned.end(); ++it) it.value() = normalised(it.value());
    rebuild();
}

void RolesEditor::setAssignment(const QString &role, const QUuid &machineId)
{
    if (!m_combos.contains(role)) return;
    m_assigned[role] = normalised(machineId);
    rebuild();
}

QUuid RolesEditor::assignment(const QString &role) const
{
    return m_assigned.value(role);
}

void RolesEditor::rebuild()
{
    const auto &tk = Theme::tokens();

    QString hostName;
    QUuid hostId;
    for (const Machine &m : m_machines) {
        if (!m.isHost) continue;
        hostName = m.name.trimmed();
        hostId = m.id;
        break;
    }
    const QString here = hostName.isEmpty() ? tr("This computer") : tr("This computer (%1)").arg(hostName);
    const QColor hereColour = hostId.isNull() ? tk.ink60 : CollabPanel::colorFor(hostId);

    for (const QString &role : roles()) {
        QComboBox *combo = m_combos.value(role);
        const QUuid assigned = m_assigned.value(role);
        const QSignalBlocker block(combo);
        combo->clear();
        combo->addItem(QIcon(dotPixmap(hereColour)), here, QUuid());

        const auto addOffline = [&](const QString &name, const QUuid &id) {
            combo->addItem(QIcon(dotPixmap(tk.ink40)), tr("%1 — not here").arg(name), id);
            const int at = combo->count() - 1;
            combo->setItemData(at, QBrush(tk.ink40), Qt::ForegroundRole);
            combo->setItemData(at, tr("%1 isn't in the show right now. Until they join, this plays on "
                                      "this computer.").arg(name), Qt::ToolTipRole);
        };

        bool found = assigned.isNull();
        for (const Machine &m : m_machines) {
            if (m.isHost || m.id.isNull()) continue;
            if (m.connected) combo->addItem(QIcon(dotPixmap(CollabPanel::colorFor(m.id))), shownName(m.name), m.id);
            else addOffline(shownName(m.name), m.id);
            if (m.id == assigned) found = true;
        }
        // Set to a machine nobody has told us about (an old show file, say):
        // keep the choice rather than quietly moving the role.
        if (!found) addOffline(tr("Another computer"), assigned);

        int select = 0;
        for (int i = 0; i < combo->count(); ++i)
            if (combo->itemData(i).toUuid() == assigned) select = i;
        combo->setCurrentIndex(select);
        combo->setToolTip(combo->itemData(select, Qt::ToolTipRole).toString());
    }
    refreshNote();
}

void RolesEditor::refreshNote()
{
    // One sentence per missing machine, naming what it was meant to play.
    QStringList lines;
    QVector<QUuid> done;
    for (const QString &role : roles()) {
        const QUuid id = m_assigned.value(role);
        if (id.isNull() || done.contains(id)) continue;
        const Machine *m = find(id);
        if (m && m->connected) continue;
        done.append(id);

        QStringList what;
        for (const QString &other : roles())
            if (m_assigned.value(other) == id) what << roleInSentence(other);
        QString list = what.value(0);
        if (what.size() == 2) list = tr("%1 and %2").arg(what[0], what[1]);
        else if (what.size() > 2) list = tr("%1, %2 and %3").arg(what[0], what[1], what[2]);
        if (!list.isEmpty()) list[0] = list[0].toUpper();

        const QString who = m ? shownName(m->name) : tr("That computer");
        lines << (what.size() == 1
                      ? tr("%1 isn't here. %2 plays on this computer until they're back.").arg(who, list)
                      : tr("%1 isn't here. %2 play on this computer until they're back.").arg(who, list));
    }
    m_note->setText(lines.join(QLatin1Char('\n')));
    m_note->setVisible(!lines.isEmpty());
    // One line under the menus at a time: the warning matters more.
    m_explain->setVisible(lines.isEmpty());

    for (const QString &role : roles()) {
        QComboBox *combo = m_combos.value(role);
        combo->setToolTip(combo->itemData(combo->currentIndex(), Qt::ToolTipRole).toString());
    }
}

bool RolesEditor::eventFilter(QObject *watched, QEvent *event)
{
    // A wheel over a closed menu would change who plays a role without
    // anyone meaning to. Let the wheel scroll whatever is behind instead.
    if (event->type() == QEvent::Wheel && qobject_cast<QComboBox *>(watched)) {
        event->ignore();
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace quewi::ui
