#include "core/EditHistory.h"

#include "core/Workspace.h"

namespace quewi::core {

EditHistory::EditHistory(QObject *parent) : QObject(parent) {}

void EditHistory::setWorkspace(const Workspace *ws)
{
    m_describer.prime(ws);
}

void EditHistory::addEntry(const Entry &e)
{
    Entry entry = e;
    if (!entry.when.isValid()) entry.when = QDateTime::currentDateTime();
    m_entries.append(entry);
    if (!entry.cueId.isNull()) m_last.insert(entry.cueId, { entry.whoId, entry.whoName });
    emit entryAdded(int(m_entries.size()) - 1);
    if (m_entries.size() > kCap) {
        const int drop = int(m_entries.size()) - kCap;
        m_entries.remove(0, drop);
        emit trimmed(drop);
    }
}

int EditHistory::addOps(const QJsonArray &ops, const Workspace *ws, const QUuid &whoId,
                        const QString &whoName)
{
    const auto described = m_describer.describe(ops, ws);
    for (const auto &d : described)
        addEntry({ QDateTime::currentDateTime(), whoId, whoName, d.cueId, d.listId, d.text });
    return int(described.size());
}

void EditHistory::clear()
{
    m_entries.clear();
    m_last.clear();
    m_describer.reset();
    emit cleared();
}

} // namespace quewi::core
