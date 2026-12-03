#pragma once

#include <QJsonObject>
#include <QPointer>
#include <QUndoCommand>
#include <QVariant>
#include <memory>

#include "core/MatrixModel.h"
#include "core/Workspace.h"

namespace quewi::cues { class Cue; }

namespace quewi::core {

class CueList;

class InsertCueCommand : public QUndoCommand {
public:
    InsertCueCommand(CueList *list, int row, std::unique_ptr<cues::Cue> cue,
                     QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    CueList *m_list;
    int m_row;
    std::unique_ptr<cues::Cue> m_storage; // holds the cue while undone
};

class RemoveCueCommand : public QUndoCommand {
public:
    RemoveCueCommand(CueList *list, int row, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    CueList *m_list;
    int m_row;
    std::unique_ptr<cues::Cue> m_storage;
};

// Swap the cue at `row` for another cue (e.g. a video cue converted to an
// audio cue). Undo puts the original object back.
class ReplaceCueCommand : public QUndoCommand {
public:
    ReplaceCueCommand(CueList *list, int row, std::unique_ptr<cues::Cue> replacement,
                      const QString &text, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    void swap();
    CueList *m_list;
    int m_row;
    std::unique_ptr<cues::Cue> m_other;   // whichever cue is NOT in the list
};

// Generic field edit. The setter is invoked via cue->setField(name, value).
class EditCueFieldCommand : public QUndoCommand {
public:
    EditCueFieldCommand(cues::Cue *cue, QString field,
                        QVariant oldValue, QVariant newValue,
                        QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;
    int  id() const override { return 1; }
    bool mergeWith(const QUndoCommand *other) override;

private:
    cues::Cue *m_cue;
    QString    m_field;
    QVariant   m_old;
    QVariant   m_new;
};

// Swap a cue's whole payload (a collaborator's edit arrives as the changed
// fields merged into the full payload). Undo restores the old payload.
class SetCuePayloadCommand : public QUndoCommand {
public:
    SetCuePayloadCommand(cues::Cue *cue, QJsonObject oldPayload, QJsonObject newPayload,
                         const QString &text = {}, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    QPointer<cues::Cue> m_cue;
    QJsonObject m_old;
    QJsonObject m_new;
};

// Move a cue from one row to another. Uses takeCue + insertCue so the
// model already routes the right inserted/removed signals.
class MoveCueCommand : public QUndoCommand {
public:
    MoveCueCommand(CueList *list, int from, int to, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    int destRowAfterTake() const;
    CueList *m_list;
    int m_from;
    int m_to;
};

class RenameCueListCommand : public QUndoCommand {
public:
    RenameCueListCommand(CueList *list, QString newName, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    CueList *m_list;
    QString  m_old;
    QString  m_new;
};

// Drag-reorder of cue-list tabs. Undoable so the new order is dirty-tracked.
class MoveCueListCommand : public QUndoCommand {
public:
    MoveCueListCommand(Workspace *ws, int from, int to, QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    Workspace *m_ws;
    int m_from;
    int m_to;
};

// A Matrix List's hand placements changed (a drag, "Line up with…",
// "Unlink"). Only the placements are swapped — the desk cache and settings
// in the same config are left alone, so undoing a drag never brings back an
// old copy of the desk's cues.
class SetMatrixPlacementsCommand : public QUndoCommand {
public:
    SetMatrixPlacementsCommand(CueList *list, std::vector<matrix::ManualPlacement> before,
                               std::vector<matrix::ManualPlacement> after, const QString &text,
                               QUndoCommand *parent = nullptr);
    void undo() override;
    void redo() override;

private:
    void apply(const std::vector<matrix::ManualPlacement> &p);
    CueList *m_list;
    std::vector<matrix::ManualPlacement> m_before, m_after;
};

} // namespace quewi::core
