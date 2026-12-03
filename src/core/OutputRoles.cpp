#include "core/OutputRoles.h"

#include <QSet>

#include <iterator>

namespace quewi::core {

const QStringList &OutputRoles::roleNames()
{
    static const QStringList names { QStringLiteral("sound"), QStringLiteral("video"),
                                     QStringLiteral("control") };
    return names;
}

void OutputRoles::setRole(const QString &role, const QUuid &machine, const QString &name)
{
    if (role.isEmpty()) return;
    bool changedSomething = false;
    if (machine.isNull()) {
        changedSomething = m_roles.remove(role) > 0;
    } else {
        if (m_roles.value(role) != machine) { m_roles.insert(role, machine); changedSomething = true; }
        if (!name.isEmpty() && m_names.value(machine) != name) { m_names.insert(machine, name); changedSomething = true; }
    }
    if (changedSomething) {
        // Forget names nothing refers to any more.
        const QList<QUuid> usedList = m_roles.values();
        const QSet<QUuid> used(usedList.cbegin(), usedList.cend());
        for (auto it = m_names.begin(); it != m_names.end();)
            it = used.contains(it.key()) ? std::next(it) : m_names.erase(it);
        emit changed();
    }
}

void OutputRoles::clear()
{
    if (m_roles.isEmpty() && m_names.isEmpty()) return;
    m_roles.clear();
    m_names.clear();
    emit changed();
}

QJsonObject OutputRoles::toJson() const
{
    if (m_roles.isEmpty()) return {};
    QJsonObject roles, names;
    for (auto it = m_roles.cbegin(); it != m_roles.cend(); ++it) {
        roles.insert(it.key(), it.value().toString());
        if (m_names.contains(it.value())) names.insert(it.value().toString(), m_names.value(it.value()));
    }
    return { { QStringLiteral("roles"), roles }, { QStringLiteral("names"), names } };
}

void OutputRoles::fromJson(const QJsonObject &o)
{
    QHash<QString, QUuid> roles;
    QHash<QUuid, QString> names;
    const QJsonObject r = o.value(QStringLiteral("roles")).toObject();
    for (auto it = r.begin(); it != r.end(); ++it) {
        const QUuid id(it.value().toString());
        if (!id.isNull()) roles.insert(it.key(), id);
    }
    const QList<QUuid> usedList = roles.values();
    const QJsonObject n = o.value(QStringLiteral("names")).toObject();
    for (auto it = n.begin(); it != n.end(); ++it) {
        const QUuid id(it.key());
        if (!id.isNull() && usedList.contains(id)) names.insert(id, it.value().toString());
    }
    if (roles == m_roles && names == m_names) return;
    m_roles = roles;
    m_names = names;
    emit changed();
}

} // namespace quewi::core
