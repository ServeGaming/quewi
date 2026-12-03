#pragma once

#include <QDateTime>
#include <QString>
#include <QUuid>
#include <QVector>
#include <QWidget>

class QComboBox;
class QEvent;
class QLabel;
class QLineEdit;
class QListView;
class QObject;
class QStackedLayout;

namespace quewi::ui {

// One edit, as the Edit History shows it.
struct HistoryRow {
    QDateTime when;
    QUuid     whoId;      // the machine that made the edit (its dot colour)
    QString   whoName;    // "Brave Otter"
    QUuid     cueId;      // the cue it was about; null = not about one cue
    QString   text;       // "Renamed cue 12 to Storm"
};

// The "Edit History" dock: every change to the show, newest at the top, with
// who made it and when. Filter by person, search the text, and double-click
// (or Enter) an edit to go to its cue. Plain data in, one signal out — it
// knows nothing about the workspace or the network.
//
// A model/view list: 5000 rows cost the same as 50.
class HistoryPanel : public QWidget {
    Q_OBJECT
public:
    // Older rows fall off the bottom past this many.
    static constexpr int kMaxRows = 5000;

    explicit HistoryPanel(QWidget *parent = nullptr);
    ~HistoryPanel() override;

    // Replaces everything. rows are in the order they happened (oldest
    // first); the newest is shown at the top.
    void setRows(const QVector<HistoryRow> &rows);
    // One more edit, the newest: goes in at the top.
    void appendRow(const HistoryRow &row);
    void clear();

    // All rows held / rows passing the filter and the search.
    int rowCount() const;
    int shownCount() const;

    // What the filter row does, for the caller (e.g. "show Sam's edits").
    // A null id = everyone.
    void setPersonFilter(const QUuid &whoId);
    QUuid personFilter() const;
    void setSearchText(const QString &text);
    QString searchText() const;

    // "14:32" for today, "Tue 14:32" for any other day.
    static QString timeText(const QDateTime &when,
                            const QDateTime &now = QDateTime::currentDateTime());

signals:
    // Double-click or Enter on an edit that is about a cue.
    void cueActivated(const QUuid &cueId);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    class Model;
    class Filter;

    void rebuildPeople();
    void notePerson(const QUuid &id, const QString &name);
    void refreshEmpty();
    void activate(int shownRow);

    struct Seen { QUuid id; QString name; };
    QVector<Seen> m_people;      // in the order first seen

    Model  *m_model = nullptr;
    Filter *m_filter = nullptr;

    QComboBox      *m_person = nullptr;
    QLineEdit      *m_search = nullptr;
    QListView      *m_view = nullptr;
    QLabel         *m_empty = nullptr;
    QStackedLayout *m_stack = nullptr;
};

} // namespace quewi::ui
