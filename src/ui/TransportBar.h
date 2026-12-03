#pragma once

#include <QPointer>
#include <QWidget>

class QLabel;
class QPushButton;

namespace quewi::cues { class Cue; }

namespace quewi::ui {

// Bottom bar: shows the next cue prominently and exposes the GO button.
// Engine wiring (actual GO firing) lands in Phase 2+; this is the surface
// the engine plugs into.
class TransportBar : public QWidget {
    Q_OBJECT
public:
    explicit TransportBar(QWidget *parent = nullptr);
    ~TransportBar() override;

public slots:
    void setNextCue(quewi::cues::Cue *cue);
    // Drives the DCA GO button — the second GO that fires the mix (DCA)
    // list against the connected console. `ready` enables it and paints it
    // live; `tooltip` explains the current next cue or why it's disabled.
    // MixView owns the mix state, so the label text is computed there and
    // handed in as a string to keep this bar free of mix types.
    void setDcaGoState(bool ready, const QString &tooltip);
    // Pause is a toggle: while paused the button reads "Resume".
    void setPaused(bool paused);
    // GO Both: next to GO while a Matrix List is up. One press fires the
    // next sound cue and the desk's next lighting cue together. Hidden on
    // every other page (GO Lights only means something in a Matrix List).
    void setGoBothState(bool visible, bool ready, const QString &tooltip);
    // ADVANCE: shown while a song with vamps / holds / skips plays; lit
    // (ready) when one is waiting for it. `text` is the button's second
    // line ("Vamp · pass 3"), `tooltip` says what pressing it will do.
    void setAdvanceState(bool visible, bool ready, const QString &text, const QString &tooltip);

signals:
    void goPressed();
    void dcaGoPressed();
    void goBothPressed();
    void advancePressed();
    void panicPressed();
    void pausePressed();
    void fadeAllPressed();

protected:
    void resizeEvent(QResizeEvent *e) override;

private:
    // The NEXT line, shortened with "…" to the room it has. It must never
    // ask for more: its width used to follow the cue's name, so every
    // selection resized the window's middle and squeezed the Inspector.
    void elideNext();
    QString m_nextText;
    QPointer<cues::Cue> m_nextCue;
    QLabel      *m_nextLabel = nullptr;
    QPushButton *m_goButton  = nullptr;
    QPushButton *m_dcaGo     = nullptr;
    QPushButton *m_goBoth    = nullptr;
    QPushButton *m_advance   = nullptr;
    QPushButton *m_pause     = nullptr;
    QPushButton *m_fadeAll   = nullptr;
    QPushButton *m_panic     = nullptr;
};

} // namespace quewi::ui
