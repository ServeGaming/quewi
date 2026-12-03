#include "ui/HistoryPanel.h"

#include "ui/CollabPanel.h"
#include "ui/Theme.h"

#include <QAbstractItemView>
#include <QAbstractListModel>
#include <QColor>
#include <QComboBox>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QLocale>
#include <QModelIndex>
#include <QPainter>
#include <QPixmap>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QStackedLayout>
#include <QStringList>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QtGlobal>
#include <QVariant>
#include <QVBoxLayout>

#include <algorithm>

namespace quewi::ui {

namespace {

enum Roles {
    WhoIdRole = Qt::UserRole + 1,   // QUuid
    WhoNameRole,                    // QString
    WhenRole,                       // QDateTime
    CueIdRole,                      // QUuid
};

constexpr int kPadX = 10;
constexpr int kPadY = 6;
constexpr int kLineGap = 2;
constexpr int kDot = 8;
constexpr int kDotGap = 7;

QString shownName(const QString &name)
{
    const QString n = name.trimmed();
    return n.isEmpty() ? HistoryPanel::tr("Someone") : n;
}

QPixmap dotPixmap(const QColor &c)
{
    QPixmap pm(16, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(QRectF(4, 4, kDot, kDot));
    return pm;
}

// The second line's font: one step down from the view's.
QFont smallFont(const QFont &base)
{
    QFont f = base;
    if (f.pixelSize() > 0) f.setPixelSize(std::max(10, f.pixelSize() - 1));
    else f.setPointSizeF(std::max(7.0, f.pointSizeF() * 0.92));
    return f;
}

// Two lines per edit: what changed, then who (their dot and name) and when.
// Painted, not built from widgets — the list can hold thousands.
class RowDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        const QFontMetrics top(option.font);
        const QFontMetrics bottom(smallFont(option.font));
        return {0, kPadY + top.height() + kLineGap + bottom.height() + kPadY};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const auto &tk = Theme::tokens();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);

        const QRect r = option.rect.adjusted(2, 1, -2, -1);
        const bool selected = option.state & QStyle::State_Selected;
        const bool hover = option.state & QStyle::State_MouseOver;
        if (selected || hover) {
            p->setPen(Qt::NoPen);
            p->setBrush(selected ? tk.bgRowSelected : tk.bgRow);
            p->drawRoundedRect(r, 3, 3);
        }

        const QFont topFont = option.font;
        const QFont bottomFont = smallFont(option.font);
        const QFontMetrics top(topFont);
        const QFontMetrics bottom(bottomFont);
        const QRect inner = option.rect.adjusted(kPadX, kPadY, -kPadX, -kPadY);

        // What changed.
        const QRect line1(inner.left(), inner.top(), inner.width(), top.height());
        p->setFont(topFont);
        p->setPen(tk.ink100);
        p->drawText(line1, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                    top.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, line1.width()));

        // Who and when. The time keeps its room; the name shortens.
        const QRect line2(inner.left(), line1.bottom() + 1 + kLineGap, inner.width(), bottom.height());
        const QString time = HistoryPanel::timeText(index.data(WhenRole).toDateTime());
        const int timeWidth = bottom.horizontalAdvance(time);
        p->setFont(bottomFont);
        p->setPen(tk.ink40);
        p->drawText(line2, Qt::AlignRight | Qt::AlignVCenter | Qt::TextSingleLine, time);

        p->setPen(Qt::NoPen);
        p->setBrush(CollabPanel::colorFor(index.data(WhoIdRole).toUuid()));
        p->drawEllipse(QRectF(line2.left(), line2.center().y() - kDot / 2.0 + 1, kDot, kDot));

        const int nameLeft = line2.left() + kDot + kDotGap;
        const int nameRoom = line2.right() - timeWidth - 10 - nameLeft;
        if (nameRoom > 0) {
            p->setPen(tk.ink60);
            p->drawText(QRect(nameLeft, line2.top(), nameRoom, line2.height()),
                        Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                        bottom.elidedText(shownName(index.data(WhoNameRole).toString()), Qt::ElideRight,
                                          nameRoom));
        }
        p->restore();
    }
};

} // namespace

// Rows are kept in the order they happened, and shown backwards: model row 0
// is the newest. Adding an edit is then one push at the end of the vector
// and one row inserted at the top of the view.
class HistoryPanel::Model : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : int(m_rows.size());
    }

    const HistoryRow &at(int row) const { return m_rows[m_rows.size() - 1 - row]; }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) return {};
        const HistoryRow &r = at(index.row());
        switch (role) {
        case Qt::DisplayRole: return r.text;
        case Qt::ToolTipRole:
            return QStringLiteral("%1\n%2 · %3").arg(r.text, shownName(r.whoName),
                                                      HistoryPanel::timeText(r.when));
        case WhoIdRole:   return r.whoId;
        case WhoNameRole: return r.whoName;
        case WhenRole:    return r.when;
        case CueIdRole:   return r.cueId;
        default:          return {};
        }
    }

    void reset(const QVector<HistoryRow> &rows)
    {
        beginResetModel();
        m_rows = rows.size() > HistoryPanel::kMaxRows ? rows.mid(rows.size() - HistoryPanel::kMaxRows) : rows;
        endResetModel();
    }

    void add(const HistoryRow &row)
    {
        if (m_rows.size() >= HistoryPanel::kMaxRows) {
            const int last = int(m_rows.size()) - 1;      // the oldest, at the bottom
            beginRemoveRows({}, last, last);
            m_rows.removeFirst();
            endRemoveRows();
        }
        beginInsertRows({}, 0, 0);
        m_rows.append(row);
        endInsertRows();
    }

    const QVector<HistoryRow> &rows() const { return m_rows; }

private:
    QVector<HistoryRow> m_rows;
};

class HistoryPanel::Filter : public QSortFilterProxyModel {
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

    void setPerson(bool everyone, const QUuid &id)
    {
        if (m_everyone == everyone && m_person == id) return;
        changing();
        m_everyone = everyone;
        m_person = id;
        changed();
    }
    bool everyone() const { return m_everyone; }
    QUuid person() const { return m_everyone ? QUuid() : m_person; }

    void setSearch(const QString &text)
    {
        const QStringList words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (words == m_words) return;
        changing();
        m_words = words;
        changed();
    }
    bool filtering() const { return !m_everyone || !m_words.isEmpty(); }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &) const override
    {
        const auto *model = static_cast<const HistoryPanel::Model *>(sourceModel());
        const HistoryRow &r = model->at(sourceRow);
        if (!m_everyone && r.whoId != m_person) return false;
        // Every word typed has to be there, in the edit or in the name.
        for (const QString &word : m_words) {
            if (!r.text.contains(word, Qt::CaseInsensitive)
                && !r.whoName.contains(word, Qt::CaseInsensitive))
                return false;
        }
        return true;
    }

private:
    // Qt 6.10 replaced invalidateFilter() with a begin/end pair; CI builds
    // on 6.8, the local kit is newer.
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    void changing() { beginFilterChange(); }
    void changed() { endFilterChange(); }
#else
    void changing() {}
    void changed() { invalidateFilter(); }
#endif

    bool        m_everyone = true;
    QUuid       m_person;
    QStringList m_words;
};

HistoryPanel::HistoryPanel(QWidget *parent)
    : QWidget(parent)
{
    const auto &tk = Theme::tokens();
    setObjectName(QStringLiteral("historyPanel"));
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(200);
    setStyleSheet(QStringLiteral(
        "QWidget#historyPanel, QWidget#historyBody, QLabel#historyEmpty { background:%1; }"
        "QListView#historyView { background:%1; border:none; outline:0; padding:0; }")
        .arg(tk.bgPanel.name()));

    m_model = new Model(this);
    m_filter = new Filter(this);
    m_filter->setSourceModel(m_model);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 10, 8, 8);
    root->setSpacing(8);

    // Whose edits, and a search.
    auto *filters = new QHBoxLayout;
    filters->setContentsMargins(2, 0, 2, 0);
    filters->setSpacing(6);
    m_person = new QComboBox(this);
    m_person->setObjectName(QStringLiteral("historyPerson"));
    m_person->setToolTip(tr("Show one person's edits, or everyone's."));
    // As wide as the longest name, up to a point; the search takes the rest.
    m_person->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_person->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    m_person->setMaximumWidth(170);
    m_person->setIconSize(QSize(16, 16));
    filters->addWidget(m_person, 0);
    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("historySearch"));
    m_search->setPlaceholderText(tr("Search edits"));
    m_search->setClearButtonEnabled(true);
    filters->addWidget(m_search, 1);
    root->addLayout(filters);

    auto *body = new QWidget(this);
    body->setObjectName(QStringLiteral("historyBody"));
    m_stack = new QStackedLayout(body);
    m_stack->setContentsMargins(0, 0, 0, 0);

    m_empty = new QLabel(body);
    m_empty->setObjectName(QStringLiteral("historyEmpty"));
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setWordWrap(true);
    m_empty->setStyleSheet(QStringLiteral("color:%1; padding:0 18px;").arg(tk.ink40.name()));
    m_stack->addWidget(m_empty);

    m_view = new QListView(body);
    m_view->setObjectName(QStringLiteral("historyView"));
    m_view->setModel(m_filter);
    m_view->setItemDelegate(new RowDelegate(m_view));
    m_view->setUniformItemSizes(true);            // one row measured, not thousands
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setMouseTracking(true);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->installEventFilter(this);
    m_stack->addWidget(m_view);
    root->addWidget(body, 1);

    connect(m_view, &QListView::doubleClicked, this,
            [this](const QModelIndex &index) { activate(index.row()); });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_filter->setSearch(text);
        refreshEmpty();
    });
    connect(m_person, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_filter->setPerson(index <= 0, m_person->itemData(index).toUuid());
        refreshEmpty();
    });
    // Enter in the search field lands in the list.
    connect(m_search, &QLineEdit::returnPressed, this, [this] {
        if (m_filter->rowCount() == 0) return;
        m_view->setFocus();
        if (!m_view->currentIndex().isValid()) m_view->setCurrentIndex(m_filter->index(0, 0));
    });

    rebuildPeople();
    refreshEmpty();
}

HistoryPanel::~HistoryPanel() = default;

QString HistoryPanel::timeText(const QDateTime &when, const QDateTime &now)
{
    if (!when.isValid()) return {};
    const QDateTime local = when.toLocalTime();
    const QLocale locale;
    if (local.date() == now.toLocalTime().date()) return locale.toString(local.time(), QStringLiteral("HH:mm"));
    return locale.toString(local, QStringLiteral("ddd HH:mm"));
}

void HistoryPanel::setRows(const QVector<HistoryRow> &rows)
{
    m_model->reset(rows);
    rebuildPeople();
    refreshEmpty();
    m_view->scrollToTop();
}

void HistoryPanel::appendRow(const HistoryRow &row)
{
    // Reading further down: stay on the same edits while new ones arrive
    // above. At the top: the new edit simply appears.
    QScrollBar *bar = m_view->verticalScrollBar();
    const int before = bar->value();
    const int shownBefore = m_filter->rowCount();

    notePerson(row.whoId, row.whoName);
    m_model->add(row);

    if (before > 0 && m_filter->rowCount() > shownBefore) {
        const int rowHeight = m_view->sizeHintForRow(0);
        if (rowHeight > 0) bar->setValue(before + rowHeight);
    }
    if (shownBefore == 0 || m_filter->rowCount() == 0) refreshEmpty();
}

void HistoryPanel::clear()
{
    setRows({});
}

int HistoryPanel::rowCount() const { return m_model->rowCount(); }
int HistoryPanel::shownCount() const { return m_filter->rowCount(); }

void HistoryPanel::setPersonFilter(const QUuid &whoId)
{
    int index = 0;
    if (!whoId.isNull()) {
        for (int i = 1; i < m_person->count(); ++i)
            if (m_person->itemData(i).toUuid() == whoId) index = i;
    }
    m_person->setCurrentIndex(index);
}

QUuid HistoryPanel::personFilter() const { return m_filter->person(); }

void HistoryPanel::setSearchText(const QString &text) { m_search->setText(text); }
QString HistoryPanel::searchText() const { return m_search->text(); }

// The person menu: "Everyone", then each person with an edit in the list,
// with the dot they have everywhere else.
void HistoryPanel::rebuildPeople()
{
    const bool wasEveryone = m_filter->everyone();
    const QUuid was = m_filter->person();

    m_people.clear();
    for (const HistoryRow &row : m_model->rows()) {
        bool known = false;
        for (Seen &seen : m_people) {
            if (seen.id != row.whoId) continue;
            seen.name = row.whoName;      // the latest name wins
            known = true;
            break;
        }
        if (!known) m_people.append({row.whoId, row.whoName});
    }

    int select = 0;
    {
        const QSignalBlocker block(m_person);
        m_person->clear();
        m_person->addItem(tr("Everyone"));
        for (const Seen &seen : m_people) {
            m_person->addItem(QIcon(dotPixmap(CollabPanel::colorFor(seen.id))), shownName(seen.name), seen.id);
            if (!wasEveryone && seen.id == was) select = m_person->count() - 1;
        }
        m_person->setCurrentIndex(select);
    }
    // The person filtered on has no edits left: back to everyone.
    m_filter->setPerson(select == 0, select == 0 ? QUuid() : was);
}

void HistoryPanel::notePerson(const QUuid &id, const QString &name)
{
    for (int i = 0; i < m_people.size(); ++i) {
        if (m_people[i].id != id) continue;
        if (m_people[i].name != name) {
            m_people[i].name = name;
            m_person->setItemText(i + 1, shownName(name));
        }
        return;
    }
    m_people.append({id, name});
    const QSignalBlocker block(m_person);      // adding at the end never changes the choice
    m_person->addItem(QIcon(dotPixmap(CollabPanel::colorFor(id))), shownName(name), id);
}

void HistoryPanel::refreshEmpty()
{
    const bool any = m_filter->rowCount() > 0;
    if (!any) {
        m_empty->setText(m_model->rowCount() == 0
            ? tr("No edits yet. Changes made on this computer — and by anyone in a shared session — "
                 "appear here.")
            : tr("No edits match. Clear the search, or pick Everyone."));
    }
    m_stack->setCurrentWidget(any ? static_cast<QWidget *>(m_view) : static_cast<QWidget *>(m_empty));
}

void HistoryPanel::activate(int shownRow)
{
    const QModelIndex index = m_filter->index(shownRow, 0);
    if (!index.isValid()) return;
    const QUuid cue = index.data(CueIdRole).toUuid();
    if (!cue.isNull()) emit cueActivated(cue);
}

bool HistoryPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_view && event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            if (m_view->currentIndex().isValid()) activate(m_view->currentIndex().row());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace quewi::ui
