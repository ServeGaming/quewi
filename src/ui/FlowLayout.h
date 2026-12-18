#pragma once

#include <QLayout>
#include <QList>
#include <QWidget>

namespace quewi::ui {

// A row that wraps: items go left to right and start a new line when the row
// is full, so a row of buttons never needs more width than its widest button.
// Wide enough, it looks exactly like a QHBoxLayout with a stretch at the end.
// (The Inspector's button rows were among the widest things in it and pushed
// its right-hand side off the panel.)
//
// Use it through FlowRow. The layout deliberately does not take part in Qt's
// height-for-width protocol: one such item makes a whole scroll area lay its
// contents out at their preferred heights instead of their minimum ones,
// which changed how every other row in the panel looked.
class FlowLayout : public QLayout {
    Q_OBJECT
public:
    explicit FlowLayout(QWidget *parent = nullptr, int hSpacing = -1, int vSpacing = -1);
    ~FlowLayout() override;

    void addItem(QLayoutItem *item) override;
    int count() const override;
    QLayoutItem *itemAt(int index) const override;
    QLayoutItem *takeAt(int index) override;
    Qt::Orientations expandingDirections() const override { return {}; }
    void setGeometry(const QRect &rect) override;
    QSize sizeHint() const override;
    QSize minimumSize() const override;
    // The height the items need in `width` px (not Qt's heightForWidth()).
    int heightFor(int width) const;

private:
    int doLayout(const QRect &rect, bool apply) const;
    int hGap() const;
    int vGap() const;

    QList<QLayoutItem *> m_items;
    int m_hSpace;
    int m_vSpace;
};

// A widget holding one wrapping row. It sets its own height to what its
// items need at the width it is given.
class FlowRow : public QWidget {
    Q_OBJECT
public:
    explicit FlowRow(QWidget *parent = nullptr);
    void addWidget(QWidget *widget);

protected:
    void resizeEvent(QResizeEvent *event) override;
    bool event(QEvent *event) override;

private:
    void fitHeight();
    FlowLayout *m_layout;
};

} // namespace quewi::ui
