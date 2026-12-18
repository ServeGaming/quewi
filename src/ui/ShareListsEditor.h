#pragma once

#include <QString>
#include <QUuid>
#include <QVector>
#include <QWidget>

class QLabel;
class QListWidget;

namespace quewi::ui {

// "SHARED WITH GUESTS": one tick per cue list, soundboard and mix (DCA) list
// of the show (docs/dev/collaboration.md, Part 3). Everything is ticked until
// the host unticks it. Plain data in, one signal out; used by the host dialog
// and the Collaboration panel.
class ShareListsEditor : public QWidget {
    Q_OBJECT
public:
    struct Item {
        QUuid   id;
        QString name;
        QString kind;      // "normal", "soundboard", "mix", "matrix"
        bool    shared = true;
    };

    explicit ShareListsEditor(QWidget *parent = nullptr);

    // Safe to call whenever lists or ticks change; emits nothing.
    void setLists(const QVector<Item> &items);
    QVector<Item> lists() const;
    int sharedCount() const;

    // Words for a list kind: "Cue list", "Soundboard", "Mix (DCA)", "Matrix".
    static QString kindLabel(const QString &kind);

signals:
    void sharedChanged(const QUuid &listId, bool shared);

private:
    void refreshNote();
    QListWidget *m_list = nullptr;
    QLabel      *m_note = nullptr;
    bool         m_filling = false;
};

} // namespace quewi::ui
