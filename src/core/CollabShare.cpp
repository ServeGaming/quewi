#include "core/CollabShare.h"

#include <QJsonArray>

#include <algorithm>

namespace quewi::core {

void CollabShare::setShared(const QUuid &listId, bool shared)
{
    if (listId.isNull() || isShared(listId) == shared) return;
    if (shared) m_unshared.remove(listId);
    else        m_unshared.insert(listId);
    emit changed();
}

void CollabShare::setUnshared(const QSet<QUuid> &ids)
{
    QSet<QUuid> clean = ids;
    clean.remove(QUuid());
    if (clean == m_unshared) return;
    m_unshared = clean;
    emit changed();
}

QJsonObject CollabShare::toJson() const
{
    if (m_unshared.isEmpty()) return {};
    QList<QUuid> ids(m_unshared.cbegin(), m_unshared.cend());
    std::sort(ids.begin(), ids.end());          // stable file contents
    QJsonArray arr;
    for (const QUuid &id : ids) arr.append(id.toString());
    return { { QStringLiteral("unshared"), arr } };
}

void CollabShare::fromJson(const QJsonObject &o)
{
    QSet<QUuid> ids;
    for (const auto &v : o.value(QStringLiteral("unshared")).toArray()) {
        const QUuid id(v.toString());
        if (!id.isNull()) ids.insert(id);
    }
    setUnshared(ids);
}

} // namespace quewi::core
