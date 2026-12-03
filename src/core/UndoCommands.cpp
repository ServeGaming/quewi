#include "core/UndoCommands.h"

#include "core/CueList.h"
#include "cues/Cue.h"

namespace quewi::core {

InsertCueCommand::InsertCueCommand(CueList *list, int row,
                                   std::unique_ptr<cues::Cue> cue,
                                   QUndoCommand *parent)
    : QUndoCommand(parent)
    , m_list(list)
    , m_row(row)
    , m_storage(std::move(cue))
{
    setText(QObject::tr("Insert cue"));
}

void InsertCueCommand::redo()
{
    if (!m_storage) return;
    m_list->insertCue(m_row, std::move(m_storage));
}

void InsertCueCommand::undo()
{
    m_storage = m_list->takeCue(m_row);
}

RemoveCueCommand::RemoveCueCommand(CueList *list, int row, QUndoCommand *parent)
    : QUndoCommand(parent)
    , m_list(list)
    , m_row(row)
{
    setText(QObject::tr("Remove cue"));
}

void RemoveCueCommand::redo()
{
    m_storage = m_list->takeCue(m_row);
}

void RemoveCueCommand::undo()
{
    if (!m_storage) return;
    m_list->insertCue(m_row, std::move(m_storage));
}

ReplaceCueCommand::ReplaceCueCommand(CueList *list, int row,
                                     std::unique_ptr<cues::Cue> replacement,
                                     const QString &text, QUndoCommand *parent)
    : QUndoCommand(parent)
    , m_list(list)
    , m_row(row)
    , m_other(std::move(replacement))
{
    setText(text);
}

void ReplaceCueCommand::swap()
{
    if (!m_list || !m_other || m_row < 0 || m_row >= m_list->cueCount()) return;
    auto out = m_list->takeCue(m_row);
    m_list->insertCue(m_row, std::move(m_other));
    m_other = std::move(out);
}

void ReplaceCueCommand::redo() { swap(); }
void ReplaceCueCommand::undo() { swap(); }

EditCueFieldCommand::EditCueFieldCommand(cues::Cue *cue, QString field,
                                         QVariant oldValue, QVariant newValue,
                                         QUndoCommand *parent)
    : QUndoCommand(parent)
    , m_cue(cue)
    , m_field(std::move(field))
    , m_old(std::move(oldValue))
    , m_new(std::move(newValue))
{
    setText(QObject::tr("Edit %1").arg(m_field));
}

void EditCueFieldCommand::redo() { m_cue->setField(m_field, m_new); }
void EditCueFieldCommand::undo() { m_cue->setField(m_field, m_old); }

bool EditCueFieldCommand::mergeWith(const QUndoCommand *other)
{
    const auto *o = dynamic_cast<const EditCueFieldCommand *>(other);
    if (!o || o->m_cue != m_cue || o->m_field != m_field) return false;
    m_new = o->m_new;
    return true;
}

SetCuePayloadCommand::SetCuePayloadCommand(cues::Cue *cue, QJsonObject oldPayload,
                                           QJsonObject newPayload, const QString &text,
                                           QUndoCommand *parent)
    : QUndoCommand(parent)
    , m_cue(cue)
    , m_old(std::move(oldPayload))
    , m_new(std::move(newPayload))
{
    setText(text.isEmpty() ? QObject::tr("Edit cue") : text);
}

void SetCuePayloadCommand::redo()
{
    if (!m_cue) return;
    m_cue->fromPayload(m_new);
    m_cue->notifyChanged();
}

void SetCuePayloadCommand::undo()
{
    if (!m_cue) return;
    m_cue->fromPayload(m_old);
    m_cue->notifyChanged();
}

MoveCueCommand::MoveCueCommand(CueList *list, int from, int to, QUndoCommand *parent)
    : QUndoCommand(parent), m_list(list), m_from(from), m_to(to)
{
    setText(QObject::tr("Move cue"));
}

int MoveCueCommand::destRowAfterTake() const
{
    // After takeCue(from), every row above shifts down by one, so a
    // requested target index past the source becomes target-1.
    return (m_to > m_from) ? m_to - 1 : m_to;
}

void MoveCueCommand::redo()
{
    auto cue = m_list->takeCue(m_from);
    if (!cue) return;
    m_list->insertCue(destRowAfterTake(), std::move(cue));
}

void MoveCueCommand::undo()
{
    auto cue = m_list->takeCue(destRowAfterTake());
    if (!cue) return;
    m_list->insertCue(m_from, std::move(cue));
}

RenameCueListCommand::RenameCueListCommand(CueList *list, QString newName, QUndoCommand *parent)
    : QUndoCommand(parent)
    , m_list(list)
    , m_old(list->name())
    , m_new(std::move(newName))
{
    setText(QObject::tr("Rename cue list"));
}

void RenameCueListCommand::redo() { m_list->setName(m_new); }
void RenameCueListCommand::undo() { m_list->setName(m_old); }

MoveCueListCommand::MoveCueListCommand(Workspace *ws, int from, int to,
                                       QUndoCommand *parent)
    : QUndoCommand(parent), m_ws(ws), m_from(from), m_to(to)
{
    setText(QObject::tr("Reorder cue lists"));
}
// The tab bar already moved itself; redo only syncs the model order. undo
// moves the element now at `to` back to `from`.
void MoveCueListCommand::redo() { if (m_ws) m_ws->moveCueList(m_from, m_to); }
void MoveCueListCommand::undo() { if (m_ws) m_ws->moveCueList(m_to, m_from); }

SetMatrixPlacementsCommand::SetMatrixPlacementsCommand(
    CueList *list, std::vector<matrix::ManualPlacement> before,
    std::vector<matrix::ManualPlacement> after, const QString &text, QUndoCommand *parent)
    : QUndoCommand(text, parent), m_list(list), m_before(std::move(before)), m_after(std::move(after))
{
}

void SetMatrixPlacementsCommand::apply(const std::vector<matrix::ManualPlacement> &p)
{
    if (!m_list) return;
    auto cfg = m_list->matrixConfig();
    cfg.placements = p;
    m_list->setMatrixConfig(cfg);
}

void SetMatrixPlacementsCommand::undo() { apply(m_before); }
void SetMatrixPlacementsCommand::redo() { apply(m_after); }

} // namespace quewi::core
