#include "ui/PlaysOnPicker.h"

#include <QSignalBlocker>

namespace quewi::ui {

namespace {
constexpr int kValueRole = Qt::UserRole;
constexpr int kNameRole  = Qt::UserRole + 1;
} // namespace

PlaysOnPicker::PlaysOnPicker(QWidget *parent)
    : QComboBox(parent)
{
    setObjectName(QStringLiteral("playsOnPicker"));
    setToolTip(tr("Where this cue plays when the show is shared. Default follows "
                  "Who plays what; a machine that isn't connected at GO falls back to that."));
    setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    setMinimumContentsLength(14);
    rebuild();
    connect(this, &QComboBox::activated, this, [this](int i) {
        if (m_rebuilding || i < 0) return;
        m_value = itemData(i, kValueRole).toString();
        m_name = itemData(i, kNameRole).toString();
        emit valueChosen(m_value, m_name);
    });
}

QString PlaysOnPicker::label(const QString &playsOn, const QString &playsOnName)
{
    if (playsOn.isEmpty()) return tr("Default (by role)");
    if (playsOn == QLatin1String("host")) return tr("This computer (the host)");
    return playsOnName.isEmpty() ? tr("another computer") : playsOnName;
}

void PlaysOnPicker::setMachines(const QList<Machine> &machines)
{
    m_machines = machines;
    rebuild();
}

void PlaysOnPicker::setValue(const QString &playsOn, const QString &playsOnName)
{
    m_value = playsOn;
    m_name = playsOn.isEmpty() || playsOn == QLatin1String("host") ? QString() : playsOnName;
    rebuild();
}

QString PlaysOnPicker::value() const { return m_value; }
QString PlaysOnPicker::valueName() const { return m_name; }

void PlaysOnPicker::rebuild()
{
    m_rebuilding = true;
    const QSignalBlocker block(this);
    clear();
    auto add = [this](const QString &text, const QString &value, const QString &name) {
        addItem(text);
        setItemData(count() - 1, value, kValueRole);
        setItemData(count() - 1, name, kNameRole);
    };
    add(label({}, {}), QString(), QString());
    add(label(QStringLiteral("host"), {}), QStringLiteral("host"), QString());
    bool found = m_value.isEmpty() || m_value == QLatin1String("host");
    if (!m_machines.isEmpty()) insertSeparator(count());
    for (const Machine &m : m_machines) {
        const QString name = m.name.isEmpty() ? tr("another computer") : m.name;
        add(m.connected ? name : tr("%1 (not here)").arg(name), m.value, m.name);
        if (m.value.compare(m_value, Qt::CaseInsensitive) == 0) found = true;
    }
    if (!found) add(tr("%1 (not here)").arg(label(m_value, m_name)), m_value, m_name);

    int at = 0;
    for (int i = 0; i < count(); ++i)
        if (itemData(i, kValueRole).toString().compare(m_value, Qt::CaseInsensitive) == 0
            && !(m_value.isEmpty() && i > 0)) { at = i; break; }
    setCurrentIndex(at);
    m_rebuilding = false;
}

} // namespace quewi::ui
