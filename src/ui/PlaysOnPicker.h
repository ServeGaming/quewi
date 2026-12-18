#pragma once

#include <QComboBox>
#include <QList>
#include <QString>

namespace quewi::ui {

// "Plays on" for a cue in a shared show (docs/dev/collaboration.md, Part 3):
// Default (by role) / This computer (the host) / a named machine. Plain data
// in, one signal out; it never touches a cue itself. The cue fields it maps
// to are "playsOn" ("" | "host" | "{uuid}") and "playsOnName".
//
// Dropping it into the Inspector (or anywhere):
//
//   auto *pick = new ui::PlaysOnPicker(this);
//   pick->setMachines(machines);                         // MainWindow::playsOnMachines()
//   pick->setValue(cue->playsOn(), cue->playsOnName());  // when the cue shown changes
//   connect(pick, &ui::PlaysOnPicker::valueChosen, this,
//           [cue, ws](const QString &v, const QString &name) {
//       auto *stack = ws->undoStack();
//       stack->beginMacro(tr("Set plays on"));
//       stack->push(new core::EditCueFieldCommand(cue, "playsOn", cue->playsOn(), v));
//       stack->push(new core::EditCueFieldCommand(cue, "playsOnName", cue->playsOnName(), name));
//       stack->endMacro();
//   });
//
// (MainWindow::applyPlaysOn does exactly that for a list of cues.)
class PlaysOnPicker : public QComboBox {
    Q_OBJECT
public:
    // A machine that can be chosen: value is its id as "{uuid}".
    struct Machine {
        QString value;
        QString name;
        bool    connected = true;
    };

    explicit PlaysOnPicker(QWidget *parent = nullptr);

    // The machines to offer (not the host: "This computer (the host)" is
    // always there). Keeps the current choice; a chosen machine that isn't
    // in the list stays, marked "not here".
    void setMachines(const QList<Machine> &machines);
    QList<Machine> machines() const { return m_machines; }

    // Show a cue's choice. Emits nothing.
    void setValue(const QString &playsOn, const QString &playsOnName);
    QString value() const;
    QString valueName() const;

    // Words for a choice: "Default (by role)", "This computer (the host)",
    // or the machine's name ("another computer" if it has none).
    static QString label(const QString &playsOn, const QString &playsOnName);

signals:
    // The user picked something (not emitted by setValue / setMachines).
    void valueChosen(const QString &playsOn, const QString &playsOnName);

private:
    void rebuild();
    QList<Machine> m_machines;
    QString m_value, m_name;
    bool m_rebuilding = false;
};

} // namespace quewi::ui
