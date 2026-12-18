#pragma once

#include "audio/AudioEngine.h"
#include "audio/LightTrigger.h"
#include "audio/PlayEvents.h"
#include "audio/Vbap.h"
#include "collab/Roles.h"   // RunPart, RouteDest: plain types, nothing to link
#include "core/Workspace.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <functional>

class QTimer;

namespace quewi::audio { class AudioCue; }

namespace quewi::core   { class Workspace; }
namespace quewi::cues   { class Cue; }
namespace quewi::audio  { class AudioEngine; }
namespace quewi::lighting { class LightingEngine; }
namespace quewi::video  { class VideoEngine; }
namespace quewi::osc    { class OscEngine; }
namespace quewi::midi   { class MidiEngine; }

namespace quewi::core { struct LightingDesk; }

namespace quewi {

// Centralised cue scheduler. MainWindow asks the engine to fire a cue;
// the engine handles pre-wait, dispatches to the right output engine,
// and chains to the next cue based on continueMode + post-wait. Replaces
// the inline dispatch that used to live in MainWindow::onGoRequested.
//
// All timing is wall-clock via QTimer — sample-accurate scheduling and
// audio-clock follow are Phase-7 polish.
class GoEngine : public QObject {
    Q_OBJECT
public:
    explicit GoEngine(QObject *parent = nullptr);
    ~GoEngine() override;

    void setWorkspace(core::Workspace *ws);
    void setAudioEngine(audio::AudioEngine *e);
    void setLightingEngine(lighting::LightingEngine *e);
    void setVideoEngine(video::VideoEngine *e);
    void setOscEngine(osc::OscEngine *e);
    void setMidiEngine(midi::MidiEngine *e);

    // Where an audio cue fired through this call plays, without touching the
    // shared cue — the soundboard's board output and "send to mic".
    struct AudioRoute {
        AudioRoute(const QByteArray &output = {}) : outputDeviceId(output) {}
        QByteArray outputDeviceId;        // empty = the cue's own device
        double     gainOffsetDb = 0.0;    // added to the cue's gain
        QByteArray mirrorDeviceId;        // also play here (e.g. the virtual mic)
        double     mirrorGainOffsetDb = 0.0;
    };
    // ── Shared outputs (docs/dev/collaboration.md, Part 2) ──
    // The HOST's router: asked once per cue, just before its action runs,
    // where that action should happen. An empty list = here, the normal way.
    // For each destination with a machine, `runner` is called (it sends the
    // run message); false from it = that machine isn't reachable, so the
    // action runs here after all. Pre-wait, continue, auto-follow and groups
    // stay on the host either way. Both empty = routing off.
    using Router = std::function<QList<collab::RouteDest>(const cues::Cue *)>;
    using RemoteRunner = std::function<bool(const QUuid &machine, const cues::Cue *cue,
                                            collab::RunPart part)>;
    void setRouter(Router router, RemoteRunner runner);
    // Panic / Fade All / Pause / Resume are also reported here so the host can
    // forward them to the machines playing for it (what: "panic", "fadeAll",
    // "pause", "resume"; seconds: the fade time). Not called for transport
    // that itself came from the host (see applyTransport).
    using TransportForwarder = std::function<void(const QString &what, double seconds)>;
    void setTransportForwarder(TransportForwarder f) { m_transportFwd = std::move(f); }

    // A GUEST's side: run the action of a cue the host sent, in "remote
    // action" mode: no pre-wait, no continue / follow, no linked fires, no
    // cueFired; a Start cue fires its target once, also in this mode. `part`
    // limits a video cue to its picture or its soundtrack. False (and a
    // status message) if this copy has no such cue.
    bool fireRemoteAction(const QUuid &cueId, collab::RunPart part = collab::RunPart::All);
    // The cues run this way that have something playing (or loading) now.
    QList<QUuid> remotePlayingIds();
    // Panic etc. as ordered by the host: runs here without being forwarded on.
    void applyTransport(const QString &what, double seconds);
    // The HOST's side: a machine playing for us says this cue ended naturally.
    // Acts as cueFinished(cue) (auto-follow and group completion carry on).
    void noteRemoteFinished(const QUuid &cueId);

    void fire(cues::Cue *cue, const AudioRoute &route = {});
    // Stop one cue's output (audio, video + its soundtrack, or a group).
    void stopCue(cues::Cue *cue) { stopTarget(cue); }

    // PANIC: cancel everything scheduled and stop every output now — audio
    // (short fade), video, and the lighting rig to black.
    void cancelAll(double fadeOutSeconds = 0.05);
    // Cancel pre-waits, continues, follows and group waits only. Output is
    // left exactly as it is.
    void cancelScheduling();
    // FADE ALL: cancel scheduling, then fade audio, video AND lights out over
    // `seconds` (it used to snap the lights to black instantly).
    void fadeAll(double seconds);
    // PAUSE: freeze every playing audio/video voice and every pending timer
    // (pre-waits, continues, wait durations) where it is; resumeAll() picks
    // them all up again. Lights are left as they are. (Pause used to be a
    // disguised panic: it stopped the audio for good and blacked out the rig.)
    void pauseAll();
    // While fade-paused, resumeAll() is fadeInAndResume() (never a snap back
    // to full level).
    void resumeAll();
    bool isPaused() const { return m_paused; }

    // FADE & PAUSE: ramp every playing audio voice (a video's soundtrack too)
    // to silence over `seconds`, remembering each one's level, then pauseAll().
    // Voices stay alive with their positions; pre-waits / continues freeze as
    // with Pause. Lights are not touched — it is for music. FADE IN & RESUME
    // undoes it: resumeAll() and ramp each remembered voice back up to the
    // level it had. Pressing fade-in while still fading out cancels the
    // pending pause and ramps up from wherever the voice is.
    void fadeOutAndPause(double seconds);
    void fadeInAndResume(double seconds);
    // True from the moment a fade-out starts until fade-in begins (so the UI
    // can switch the instant the operator presses): fading out OR paused by it.
    bool isFadePaused() const { return m_fadeOut || m_fadePaused; }
    bool isFadingOut() const { return m_fadeOut; }
    // Used when resumeAll() has to pick a fade time itself (plain Resume).
    void setFadePauseSeconds(double s) { m_fadePauseSeconds = s > 0.05 ? s : 0.05; }

    // Where the playhead belongs after GO fired `fired`: past the whole
    // auto-continue / auto-follow chain (those cues fire on their own) and
    // past every fired group's children (they fire with their group).
    // nullptr = past the end of the list.
    cues::Cue *standbyAfter(cues::Cue *fired) const;

    // Set of audio voice ids currently alive. The soundboard polls this to
    // light pads whose cue is playing (a cue is playing when its
    // currentVoiceId() is in this set). Cheap; safe to call at a few Hz.
    QSet<quint64> activeAudioVoiceIds() const;

    // Lighting triggers (audio::LightTrigger). While armed, a playing song
    // sends its triggers as the playhead passes them; disarmed, songs still
    // play and keep their place, they just don't send. Per computer
    // (QSettings "triggers/armed"), on by default.
    void setTriggersArmed(bool armed);
    bool triggersArmed() const { return m_triggersArmed; }
    // Send one action now — the editor's Test buttons and the OSC "test"
    // verb. `context` is the cue whose trigger it is (it finds "fire cue"
    // targets in its own list first, and a trigger can't fire its own cue).
    bool sendTriggerAction(const audio::TriggerAction &action, const cues::Cue *context);
    // A simple-mode action ("Go to cue", "GO"…), sent to the lighting desk in
    // Preferences — or to `desk` (tests). Also the Matrix List's GO Lights.
    bool sendDeskAction(const audio::TriggerAction &action);
    bool sendDeskAction(const audio::TriggerAction &action, const core::LightingDesk &desk);

    // The lighting triggers coming up in every song playing now, soonest
    // first (Show Mode's "next hit" and the Lighting panel). Live: reads the
    // positions the trigger runner last saw, moved on by the time since.
    struct UpcomingTrigger {
        QPointer<cues::Cue> owner;        // the cue that was fired
        QUuid   triggerId;
        QString name;
        QString does;                     // the action's one-line summary
        double  inSeconds = 0.0;          // from now
        bool    exit   = false;           // a range's end
        bool    paused = false;           // its song is paused
    };
    std::vector<UpcomingTrigger> upcomingTriggers(int max = 8) const;

    // Vamps, repeats, holds and skips (audio::PlayEvents) in the songs
    // playing now — what Advance would act on. Most urgent first: a hold,
    // then a vamp, then a skip (the newest song first within each); repeats
    // and vamps already on their way out are listed (Show Mode shows them)
    // but Advance passes over them, and so are songs playing on towards
    // their next one (state Normal, so the operator can get ready).
    struct PlayingEvent {
        QPointer<audio::AudioCue> cue;
        quint64 voice = 0;
        audio::ActiveVoice::PlayState state = audio::ActiveVoice::PlayState::Normal;
        audio::PlayEvent event;           // the vamp / hold / skip it's in
        int     pass = 0;                 // vamp / repeat passes finished
        // Playing on (state Normal): `event` is the next one coming, this
        // many seconds of the song away.
        double  inSeconds = -1.0;
        bool    advanceable() const;
        QString describe() const;         // "Vamping (pass 3) — Advance to go on"
    };
    std::vector<PlayingEvent> playingEvents() const;
    // ADVANCE: move the most urgent of those on (see AudioEngine::advance).
    // false (and a status message) when nothing is waiting for it.
    bool advance();
    // The same for one cue (the Devamp cue, OSC /quewi/cue/<n>/advance).
    bool advanceCue(cues::Cue *cue);

signals:
    void cueFired(quewi::cues::Cue *cue);
    // Emitted when a cue's primary effect has completed:
    //   - LightFade / Fade / Wait: after their declared duration
    //   - Memo / OSC / MIDI / MSC / Start / Stop / Goto / Pause /
    //     Load / Reset / Devamp / Light (static): immediately after
    //     fire (these have no runtime; the wire trip IS the cue)
    //   - Audio / Video: NOT emitted here; AudioEngine::voiceFinished
    //     and VideoEngine::voiceFinished are the authoritative
    //     signals — MainWindow maps those to cueFinished separately
    //   - Group: once every child it fired has finished (so an auto-follow
    //     group continues after its contents, like QLab)
    void cueFinished(quewi::cues::Cue *cue);
    void statusMessage(const QString &msg);
    void gotoRequested(quewi::core::CueId targetId);
    void pausedChanged(bool paused);
    // Fade & Pause began (true) / Fade In & Resume began or it was cleared
    // (false). True covers the fade-out ramp as well as the paused time after.
    void fadePauseChanged(bool fadePaused);
    // A playing song sent one of its triggers. owner is the cue that was
    // fired (the video cue for a video's soundtrack); exit = a range's end.
    void triggerFired(quewi::cues::Cue *owner, const QUuid &triggerId,
                      const QString &triggerName, bool exit);
    void triggersArmedChanged(bool armed);
    // Guest: a cue run for the host (fireRemoteAction) reached its natural end.
    void remoteCueFinished(const QUuid &cueId);

private:
    void runFire(cues::Cue *cue, const AudioRoute &route);
    // Play an audio cue's sound (an AudioCue, or a VideoCue's soundtrack;
    // owner is the cue named in the status line). Returns the voice id.
    quint64 fireSound(audio::AudioCue *audioCue, const AudioRoute &route, cues::Cue *owner);
    // GO on a track that hasn't decoded its first audio yet: keep checking
    // and play it the moment it can (instead of giving up). Panic cancels
    // the wait, Pause freezes it, a Stop cue aimed at the track drops it.
    void waitThenFireSound(audio::AudioCue *audioCue, const AudioRoute &route,
                           cues::Cue *owner, int waitedMs);
    void doFire(cues::Cue *cue, const AudioRoute &route = {});
    void scheduleContinue(cues::Cue *cue, double delaySeconds);
    cues::Cue *nextCueAfter(cues::Cue *cue) const;
    // Resolve a target id: the firing cue's OWN list first (a Fade in list A
    // must find its target while list B's tab is on screen), then every list.
    cues::Cue *findCue(core::CueId id, const cues::Cue *context = nullptr) const;
    // First ARMED cue after `cue` in its own list, skipping ids in `skip`.
    cues::Cue *nextArmedAfter(const cues::Cue *cue, const QSet<core::CueId> &skip) const;
    // Every cue nested under `cue` if it's a group (children, grandchildren…).
    QSet<core::CueId> descendantsOf(const cues::Cue *cue) const;
    // Stop cue behaviour on any target: audio, video, or a whole group.
    void stopTarget(cues::Cue *target, int depth = 0);
    // A child of a running group finished; finishes the group when it's the last.
    void noteChildFinished(cues::Cue *child);
    void clearPauseState();
    void resumeNow();                 // the plain resume, no fade logic
    void clearFadePause();            // drop fade-pause state (panic, Fade All, a clean end)
    void onFadeTimer();
    // Every delayed action goes through here so Panic cancels it and Pause
    // freezes it. (Some used to be untracked QTimer::singleShots: a Wait's
    // "finished" timer survived a panic and could release a later follow early.)
    void after(int ms, std::function<void()> fn);

    // Auto-follow: a cue is added to m_followPending when it fires in
    // AutoFollow mode, and its continue is triggered only when its action
    // actually finishes — cueFinished (instant/duration cues) or a voice's
    // NATURAL end (audio/video). cancelAll() empties the set so a panic or a
    // manual stop never advances the list. tryFollow() fires the deferred
    // continue iff the cue is still pending (i.e. not cancelled).
    void tryFollow(cues::Cue *cue);
    void onCueFinishedFollow(cues::Cue *cue);
    void onAudioVoiceFinishedNatural(quint64 voiceId);
    void onVideoVoiceFinishedNatural(quint64 voiceId);
    QSet<cues::Cue *> m_followPending;

    Router             m_router;
    RemoteRunner       m_remoteRunner;
    TransportForwarder m_transportFwd;
    bool               m_remoteAction = false;                  // inside fireRemoteAction
    collab::RunPart    m_remotePart = collab::RunPart::All;
    bool               m_applyingTransport = false;
    QSet<QUuid>        m_remoteRun;                             // cues run on the host's behalf
    // Tracks GO'd while still loading, waiting to start (waitThenFireSound).
    QSet<audio::AudioCue *> m_soundWaiting;

    // Raw pointers — MainWindow owns both us and the engines and outlives us.
    core::Workspace              *m_workspace = nullptr;
    audio::AudioEngine           *m_audio = nullptr;
    lighting::LightingEngine     *m_lighting = nullptr;
    video::VideoEngine           *m_video = nullptr;
    osc::OscEngine               *m_osc = nullptr;
    midi::MidiEngine             *m_midi = nullptr;

    QList<QTimer *> m_pending;

    // Running groups → the children they fired that haven't finished yet.
    // Keyed by id (not pointer) so a group deleted mid-run can't dangle.
    QHash<core::CueId, QSet<core::CueId>> m_groupRemaining;

    // Pause state: which voices WE paused (so resume doesn't wake ones a
    // Pause cue paused on purpose) and each frozen timer's remaining ms.
    bool                 m_paused = false;
    QList<quint64>       m_pausedAudio;
    QList<quint64>       m_pausedVideo;
    QHash<QTimer *, int> m_frozenTimers;

    // Fade & Pause. m_fadeOut = ramping down, the pause still pending;
    // m_fadePaused = the ramp ended and pauseAll() ran; m_fadeIn = the ramp
    // back up (levels are kept until it ends). m_fadeLevels: each voice's
    // level before the ramp, by voice id.
    bool                 m_fadeOut = false;
    bool                 m_fadePaused = false;
    bool                 m_fadeIn = false;
    double               m_fadePauseSeconds = 2.0;
    QHash<quint64, double> m_fadeLevels;
    QTimer              *m_fadeTimer = nullptr;

    // Nesting depth of synchronous fires (Start / Group children / links).
    // Past a limit, fires bounce through the event loop instead of
    // recursing, so a self-starting loop can't overflow the stack.
    int m_fireDepth = 0;

    // Object-audio trajectory ticker. While at least one playing audio
    // cue has a non-trivial trajectory, a 30 Hz timer recomputes VBAP
    // gains from the cue's current playback position and pushes them
    // into the AudioEngine.
    struct TrajectoryEntry {
        QPointer<audio::AudioCue> cue;
        QList<audio::Speaker>     speakers;
        int                       outChannels = 0;
    };
    QHash<quint64, TrajectoryEntry> m_trajectories;   // keyed by VoiceId
    QTimer                          *m_trajectoryTimer = nullptr;
    void onTrajectoryTick();

    // Lighting-trigger runs: one per playing voice of a song that has
    // triggers. Follows the soundtrack's audio voice, or — for a video
    // playing silent — the video player's position.
    struct TriggerRun {
        QPointer<audio::AudioCue> sound;   // whose triggers
        QPointer<cues::Cue>       owner;   // what was fired
        quint64                   audioVoice = 0;
        quint64                   videoVoice = 0;
        audio::TriggerTracker     tracker;
        QElapsedTimer             wall;
        QElapsedTimer             sinceTick;    // for upcomingTriggers between ticks
        bool                      paused = false;
    };
    std::vector<TriggerRun> m_triggerRuns;
    // Audio cues fired with vamps / holds / skips, so Advance can find them.
    // By voice, not by cue: a song fired again while its first voice is
    // still vamping has two, and Advance must be able to reach both.
    struct PlayEventsVoice { QPointer<audio::AudioCue> cue; quint64 voice = 0; };
    std::vector<PlayEventsVoice> m_withPlayEvents;
    void notePlayEventsCue(audio::AudioCue *c, quint64 voice);
    static std::vector<double> barTimesOf(const audio::AudioCue *c);
    // Live edits: what was last pushed to a playing voice (by voice id), so
    // an unrelated change to the cue doesn't push again.
    QHash<quint64, std::pair<audio::PlayEvents, std::vector<double>>> m_sentPlayEvents;
    void onPlayingSoundChanged();
    QTimer *m_triggerTimer = nullptr;
    bool    m_triggersArmed = true;
    void startTriggers(audio::AudioCue *sound, cues::Cue *owner,
                       quint64 audioVoice, quint64 videoVoice);
    void onTriggerTick();
    void sendTriggerEvents(TriggerRun &run, const std::vector<audio::TriggerEvent> &events);
};

} // namespace quewi
