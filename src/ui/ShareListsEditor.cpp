#include "ui/ShareListsEditor.h"

#include "ui/Theme.h"

#include <QLabel>
#include <QListWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace quewi::ui {

namespace {
constexpr int kIdRole   = Qt::UserRole;
constexpr int kKindRole = Qt::UserRole + 1;
constexpr int kNameRole = Qt::UserRole + 2;
constexpr int kRowHeight = 24;
constexpr int kMaxRows = 4;      // the host dialog has to fit a laptop: scroll past four
} // namespace

ShareListsEditor::ShareListsEditor(QWidget *parent)
    : QWidget(parent)
{
    const auto &tk = Theme::tokens();
    setObjectName(QStringLiteral("collabShareLists"));
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(4);

    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("collabShareList"));
    m_list->setSelectionMode(QAbstractItemView::NoSelection);
    m_list->setFocusPolicy(Qt::StrongFocus);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setTextElideMode(Qt::ElideRight);
    m_list->setUniformItemSizes(true);
    m_list->setStyleSheet(QStringLiteral(
        "QListWidget { background:%1; border-radius:4px; }"
        "QListWidget::item { padding:2px 8px; min-height:%2px; }"
        "QListWidget::item:hover { background:transparent; }")
        .arg(tk.bgPanel.name()).arg(kRowHeight - 4));
    lay->addWidget(m_list);

    m_note = new QLabel(this);
    m_note->setObjectName(QStringLiteral("collabShareNote"));
    m_note->setWordWrap(true);
    m_note->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(tk.ink40.name()));
    lay->addWidget(m_note);

    connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        if (m_filling || !item) return;
        refreshNote();
        emit sharedChanged(item->data(kIdRole).toUuid(), item->checkState() == Qt::Checked);
    });
    setLists({});
}

QString ShareListsEditor::kindLabel(const QString &kind)
{
    if (kind == QLatin1String("soundboard")) return tr("Soundboard");
    if (kind == QLatin1String("mix"))        return tr("Mix (DCA)");
    if (kind == QLatin1String("matrix"))     return tr("Matrix");
    return tr("Cue list");
}

void ShareListsEditor::setLists(const QVector<Item> &items)
{
    m_filling = true;
    m_list->clear();
    for (const Item &it : items) {
        const QString name = it.name.trimmed().isEmpty() ? tr("Untitled") : it.name.trimmed();
        auto *row = new QListWidgetItem(QStringLiteral("%1  ·  %2").arg(name, kindLabel(it.kind)), m_list);
        row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        row->setCheckState(it.shared ? Qt::Checked : Qt::Unchecked);
        row->setData(kIdRole, it.id);
        row->setData(kKindRole, it.kind);
        row->setData(kNameRole, it.name);
        row->setToolTip(it.shared ? tr("%1 is shared: guests see and follow it.").arg(name)
                                  : tr("%1 stays on this computer: guests don't get it, or its files.").arg(name));
    }
    const int rows = std::clamp(int(items.size()), 1, kMaxRows);
    m_list->setFixedHeight(rows * kRowHeight + 6);
    m_filling = false;
    refreshNote();
}

QVector<ShareListsEditor::Item> ShareListsEditor::lists() const
{
    QVector<Item> out;
    for (int i = 0; i < m_list->count(); ++i) {
        const auto *row = m_list->item(i);
        out.push_back({ row->data(kIdRole).toUuid(), row->data(kNameRole).toString(),
                        row->data(kKindRole).toString(), row->checkState() == Qt::Checked });
    }
    return out;
}

int ShareListsEditor::sharedCount() const
{
    int n = 0;
    for (int i = 0; i < m_list->count(); ++i) n += m_list->item(i)->checkState() == Qt::Checked;
    return n;
}

void ShareListsEditor::refreshNote()
{
    const int total = m_list->count();
    const int shared = sharedCount();
    if (total == 0) m_note->setText(tr("The show has no lists yet."));
    else if (shared == total) m_note->setText(tr("Guests get every list. Untick one to keep it on this computer."));
    else if (shared == 0) m_note->setText(tr("Nothing is shared: guests see an empty list."));
    else m_note->setText(tr("Guests get %1 of %2 lists; the others, and their files, stay here.")
                             .arg(shared).arg(total));
}

} // namespace quewi::ui
