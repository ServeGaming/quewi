#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QPointer>
#include <QString>
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QTimer;
class QWidget;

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

    // The transport buttons the operator can hide in Preferences. Hiding one
    // never disables its keyboard shortcut (Space = GO, Esc = Panic …).
    enum class Button { Go, DcaGo, GoBoth, Advance, Pause, FadeAll, Panic };
    static QList<Button> allButtons();
    // QSettings key ("transport/showGo" …) — shared with the Preferences page.
    static QString settingsKey(Button b);
    static QString listGoSettingsKey();   // "transport/listGoButtons"

    // One entry per Normal cue list, in tab order.
    struct ListGo {
        QString id;        // the cue list's id (opaque to the bar)
        QString name;      // shown as "GO · name", elided to fit
        QString tooltip;   // that list's standby cue
        bool    ready = false;   // has a cue to fire (green) vs nothing left
    };

    // Show/hide a transport button for good (the Preferences choice). The
    // contextual ones (GO Both, ADVANCE) also still need their own state.
    void setButtonShown(Button b, bool shown);
    bool buttonShown(Button b) const;
    // Replace the per-list GO buttons. They only appear while the preference
    // is on AND there are 2+ lists (one list's own GO is the GO button).
    void setListGoButtons(const QList<ListGo> &lists);
    void setListGoEnabled(bool on);
    bool listGoEnabled() const { return m_listGoEnabled; }
    // Cheap refresh of one list's button after its standby moved.
    void setListGoState(const QString &id, bool ready, const QString &tooltip);
    QPushButton *listGoButton(const QString &id) const;
    bool holdFadeEnabled() const { return m_holdFadeEnabled; }
    bool fadePaused() const { return m_fadePaused; }
    // Blink phase (true = the lit half), for tests.
    bool blinkLit() const { return m_blinkLit; }
    bool blinking() const;
    static constexpr int kHoldMs = 500;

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
    // Fade & Pause is under way or holding (GoEngine::isFadePaused): the Fade
    // All button turns into "Fade In" (a click asks for fadeInPressed), the
    // Pause button reads "Resume", and both blink calmly (~1 Hz).
    void setFadePaused(bool fadePaused);
    // Hold Fade All ~0.5 s to fade out and pause (fadeAllHeld). Off = the
    // button is exactly the plain Fade All.
    void setHoldFadeEnabled(bool on);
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
    void listGoPressed(const QString &listId);
    void dcaGoPressed();
    void goBothPressed();
    void advancePressed();
    void panicPressed();
    void pausePressed();
    void fadeAllPressed();
    void fadeAllHeld();       // Fade All held down: fade out and pause
    void fadeInPressed();     // the button, while fade-paused: fade in and resume

protected:
    void resizeEvent(QResizeEvent *e) override;
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    // The NEXT line, shortened with "…" to the room it has. It must never
    // ask for more: its width used to follow the cue's name, so every
    // selection resized the window's middle and squeezed the Inspector.
    void elideNext();
    void refreshFadeUi();
    void applyBlinkColors();
    void holdTick();
    void stopHold();
    void applyVisibility();
    void updateListGoVisibility();
    void restyle(QPushButton *b, const char *state);
    QPushButton *buttonWidget(Button b) const;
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
    // Per-list GO strip: a horizontally scrolling row under the NEXT label.
    // Its width never counts toward the bar's minimum (Ignored policy), so
    // 2 lists or 20 with long names can't squeeze the window's middle.
    QWidget     *m_listRow    = nullptr;   // full-width row holding the strip
    QScrollArea *m_listStrip  = nullptr;
    QWidget     *m_listInner  = nullptr;
    QHBoxLayout *m_listLayout = nullptr;
    QList<ListGo> m_lists;
    bool m_listGoEnabled = true;
    bool m_hidden[7] = {};          // user-hidden, by Button
    bool m_goBothWanted = false;    // contextual state, by setGoBothState
    bool m_advanceWanted = false;
    // Fade & Pause UI
    bool m_paused = false;
    bool m_fadePaused = false;
    bool m_holdFadeEnabled = false;
    bool m_holdFired = false;
    bool m_blinkLit = false;
    QTimer *m_holdTimer = nullptr;      // fires at kHoldMs
    QTimer *m_holdTick = nullptr;       // repaints the fill
    QElapsedTimer m_holdClock;
    QWidget *m_holdFill = nullptr;      // progress overlay on Fade All
    QTimer *m_blinkTimer = nullptr;
};

} // namespace quewi::ui
