#pragma once

#include <QLabel>

namespace quewi::ui {

// A label for text that can be any length (a cue name, a file name, a path,
// an error from a decoder). It never asks for more width than a few
// characters: what doesn't fit is cut with "…" and the whole text is in the
// tooltip. With maxLines > 1 it wraps onto that many lines first.
//
// A plain QLabel asks to be as wide as its text, which is how one long name
// could push a whole panel off the edge of the window.
class ElidedLabel : public QLabel {
    Q_OBJECT
public:
    explicit ElidedLabel(QWidget *parent = nullptr);
    explicit ElidedLabel(const QString &text, QWidget *parent = nullptr);

    void setElideMode(Qt::TextElideMode mode);
    void setMaxLines(int lines);      // 1 (default) = a single elided line
    int maxLines() const { return m_maxLines; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    bool hasHeightForWidth() const override { return m_maxLines > 1; }
    int heightForWidth(int width) const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    bool event(QEvent *event) override;

private:
    QStringList linesFor(int width, bool *cut = nullptr) const;
    QMargins frame() const;

    Qt::TextElideMode m_mode = Qt::ElideRight;
    int m_maxLines = 1;
};

} // namespace quewi::ui
