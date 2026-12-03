#pragma once

#include <QColor>
#include <QSize>
#include <QString>
#include <QWidget>

class QEnterEvent;
class QEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;

namespace quewi::ui {

// The small chip in the status bar's corner that says who this computer is:
// a dot in its colour and its name ("Brave Otter"), and — while in a shared
// show — what it's doing ("· Hosting", "· Joined Sam's MacBook"). Click it
// (or Space / Enter with the keyboard) to open the Collaboration panel.
// Plain data in, one signal out.
class NameChip : public QWidget {
    Q_OBJECT
public:
    explicit NameChip(QWidget *parent = nullptr);

    // This computer's name. Also sets the tooltip.
    void setName(const QString &name);
    QString name() const { return m_name; }

    // The dot. Use CollabPanel::colorFor(machineId) so it matches the dots
    // everyone else sees.
    void setColor(const QColor &color);
    QColor color() const { return m_color; }

    // "Hosting" / "Joined Sam's MacBook"; empty = not in a shared show. A
    // leading "· " is fine and is not doubled.
    void setSessionText(const QString &text);
    QString sessionText() const { return m_session; }

    // Everything the chip says, as one string: "Brave Otter · Hosting".
    QString text() const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    QString shownName() const;
    QString sessionSuffix() const;

    QString m_name;
    QString m_session;
    QColor  m_color;
    bool    m_hover = false;
    bool    m_down = false;
};

} // namespace quewi::ui
