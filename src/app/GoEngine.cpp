#include "GoEngine.h"

#include "audio/AudioCue.h"
#include "audio/DeskCommands.h"
#include "audio/AudioEngine.h"
#include "audio/Db.h"
#include "audio/AudioTrajectory.h"
#include "audio/SpeakerPatch.h"
#include "audio/Vbap.h"
#include "core/CueList.h"
#include "core/Features.h"
#include "core/LightingDesk.h"
#include "core/PatchManager.h"
#include "core/Workspace.h"
#include "cues/Cue.h"
#include "cues/FadeCue.h"
#include "cues/GroupCue.h"
#include "cues/MemoCue.h"
#include "cues/TargetingCue.h"
#include "cues/WaitCue.h"
#include "lighting/LightCue.h"
#include "lighting/LightingEngine.h"
#include "midi/MidiCue.h"
#include "midi/MidiEngine.h"
#include "osc/OscCue.h"
#include "osc/OscEngine.h"
#include "video/VideoCue.h"
#include "video/VideoEngine.h"

#include <QRandomGenerator>
#include <QSettings>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace quewi {

namespace {

// The list a cue lives in (cues are parented to their CueList).
core::CueList *listOf(const cues::Cue *c)
{
    return c ? qobject_cast<core::CueList *>(c->parent()) : nullptr;
}

QString nameOf(const cues::Cue *c)
{
    return c->name().isEmpty() ? c->typeName() : c->name();
}

// Synchronous fires nest (Start → target, Group → children, links). Past this
// depth a fire is bounced through the event loop instead — see fire().
constexpr int kMaxFireDepth = 16;

} // namespace

GoEngine::GoEngine(QObject *parent) : QObject(parent)
{
    // Instant/duration cues (memo, wait, fade, light-fade, …) advertise their
    // completion via cueFinished; route that into the auto-follow check.
    connect(this, &GoEngine::cueFinished, this, &GoEngine::onCueFinishedFollow);
    m_triggersArmed = QSettings().value(QStringLiteral("triggers/armed"), true).toBool();
}
GoEngine::~GoEngine()
{
    m_transportFwd = nullptr;   // no forwarding from a dying engine
    cancelAll(0.0);
}

void GoEngine::onTrajectoryTick()
{
    if (!m_audio) { m_trajectories.clear(); return; }

    const auto active = m_audio->activeVoices();
    QHash<quint64, double> posByVoice;
    posByVoice.reserve(active.size());
    for (const auto &av : active) posByVoice.insert(av.id, av.positionSeconds);

    for (auto it = m_trajectories.begin(); it != m_trajectories.end(); ) {
        const auto vid  = it.key();
        auto      &rec  = it.value();
        if (!posByVoice.contains(vid) || !rec.cue) {
            it = m_trajectories.erase(it);
            continue;
        }
        // positionSeconds is the voice's position IN THE FILE; trajectory
        // time is seconds since the cue started, i.e. since trim-in.
        const double t = std::max(0.0, posByVoice.value(vid) - rec.cue->trimInSeconds());
        const auto sample = rec.cue->trajectory().sampleAt(t);
        audio::Vbap v(rec.speakers);
        const auto gains = v.gains(static_cast<float>(sample.azimuthDeg),
                                   static_cast<float>(sample.elevationDeg),
                                   static_cast<float>(sample.spread),
                                   rec.outChannels);
        m_audio->setVoiceChannelGains(vid, gains);
        ++it;
    }

    if (m_trajectories.isEmpty() && m_trajectoryTimer) {
        m_trajectoryTimer->stop();
    }
}

void GoEngine::setWorkspace(core::Workspace *ws)              { m_workspace = ws; }
void GoEngine::setAudioEngine(audio::AudioEngine *e)
{
    m_audio = e;
    // Only a natural EOF advances an auto-follow audio cue (never a stop).
    if (m_audio)
        connect(m_audio, &audio::AudioEngine::voiceFinishedNatural,
                this, &GoEngine::onAudioVoiceFinishedNatural,
                Qt::UniqueConnection);
}
void GoEngine::setLightingEngine(lighting::LightingEngine *e) { m_lighting = e; }
void GoEngine::setVideoEngine(video::VideoEngine *e)
{
    m_video = e;
    if (m_video)
        connect(m_video, &video::VideoEngine::voiceFinishedNatural,
                this, &GoEngine::onVideoVoiceFinishedNatural,
                Qt::UniqueConnection);
}
void GoEngine::setOscEngine(osc::OscEngine *e)                { m_osc = e; }
void GoEngine::setMidiEngine(midi::MidiEngine *e)             { m_midi = e; }

// ── Lookups ────────────────────────────────────────────────────────────

cues::Cue *GoEngine::findCue(core::CueId id, const cues::Cue *context) const
{
    if (!m_workspace || id.isNull()) return nullptr;
    if (auto *own = listOf(context)) {
        for (int row = 0; row < own->cueCount(); ++row)
            if (auto *c = own->cueAt(row); c && c->id() == id) return c;
    }
    for (const auto &list : m_workspace->cueLists())
        for (int row = 0; row < list->cueCount(); ++row)
            if (auto *c = list->cueAt(row); c && c->id() == id) return c;
    return nullptr;
}

QSet<core::CueId> GoEngine::descendantsOf(const cues::Cue *cue) const
{
    QSet<core::CueId> out;
    auto *group = qobject_cast<const cues::GroupCue *>(cue);
    if (!group) return out;
    QList<core::CueId> stack = group->childIds();
    while (!stack.isEmpty()) {
        const core::CueId id = stack.takeLast();
        if (out.contains(id) || id == cue->id()) continue;   // cycle-safe
        out.insert(id);
        if (auto *sub = qobject_cast<cues::GroupCue *>(findCue(id, cue)))
            stack.append(sub->childIds());
    }
    return out;
}

cues::Cue *GoEngine::nextArmedAfter(const cues::Cue *cue, const QSet<core::CueId> &skip) const
{
    // Walk the cue's OWN list. It used to walk whichever list tab was on
    // screen, so switching tabs mid-chain made the continue silently stop.
    auto *list = listOf(cue);
    if (!list && m_workspace) list = m_workspace->activeCueList();
    if (!list || !cue) return nullptr;
    const int n = list->cueCount();
    for (int row = list->rowOf(const_cast<cues::Cue *>(cue)) + 1; row > 0 && row < n; ++row) {
        // Skip disarmed cues so a chain lands on the next ARMED cue instead
        // of dead-ending on a disarmed one (fire() would no-op).
        auto *c = list->cueAt(row);
        if (c && c->isArmed() && !skip.contains(c->id())) return c;
    }
    return nullptr;
}

cues::Cue *GoEngine::nextCueAfter(cues::Cue *cue) const
{
    // A group's children are rows right after it, but they fire WITH the
    // group — continuing into them would fire them a second time.
    return nextArmedAfter(cue, descendantsOf(cue));
}

cues::Cue *GoEngine::standbyAfter(cues::Cue *fired) const
{
    if (!fired) return nullptr;
    QSet<core::CueId> skip = descendantsOf(fired);
    const cues::Cue *c = fired;
    // Everything the auto-continue / auto-follow chain will fire by itself is
    // not a GO target: the playhead jumps past the whole chain, as in QLab.
    // (It used to stop on the second cue of the chain, so the next GO fired
    // cues the chain had already played.)
    for (int guard = 0; c && c->continueMode() != cues::ContinueMode::DoNotContinue
                        && guard < 100000; ++guard) {
        auto *n = nextArmedAfter(c, skip);
        if (!n) return nullptr;              // the chain runs off the end
        skip.unite(descendantsOf(n));
        c = n;
    }
    return nextArmedAfter(c, skip);
}

// ── Firing ─────────────────────────────────────────────────────────────

void GoEngine::after(int ms, std::function<void()> fn)
{
    auto *t = new QTimer(this);
    t->setSingleShot(true);
    m_pending.append(t);
    connect(t, &QTimer::timeout, this, [this, t, fn = std::move(fn)] {
        m_pending.removeAll(t);
        m_frozenTimers.remove(t);
        t->deleteLater();
        fn();
    });
    t->start(std::max(0, ms));
}

void GoEngine::fire(cues::Cue *cue, const AudioRoute &route)
{
    if (!cue || !cue->isArmed()) return;

    // Start and Group cues fire their targets inline, so a cycle — a group
    // that Starts itself (the usual "loop this" setup), or two Starts aimed
    // at each other — used to recurse until the stack overflowed and quewi
    // crashed. Past a sane depth, bounce through the event loop instead: the
    // loop still runs, but on a flat stack.
    if (m_fireDepth >= kMaxFireDepth) {
        QPointer<cues::Cue> guard(cue);
        after(0, [this, guard, route] {
            if (guard) fire(guard, route);
        });
        return;
    }

    const double preWait = cue->preWait();
    if (preWait > 0.0) {
        QPointer<cues::Cue> guard(cue);
        after(static_cast<int>(preWait * 1000.0), [this, guard, route] {
            if (guard) runFire(guard, route);
        });
    } else {
        runFire(cue, route);
    }
}

void GoEngine::runFire(cues::Cue *cue, const AudioRoute &route)
{
    ++m_fireDepth;
    doFire(cue, route);
    --m_fireDepth;
}

void GoEngine::stopTarget(cues::Cue *target, int depth)
{
    if (!target || depth > 32) return;
    // A stopped cue must never advance an auto-follow chain.
    m_followPending.remove(target);
    if (auto *snd = video::VideoCue::audioOf(target)) m_soundWaiting.remove(snd);
    if (auto *ac = qobject_cast<audio::AudioCue *>(target)) {
        if (m_audio && ac->currentVoiceId() != 0) m_audio->stop(ac->currentVoiceId(), 0.1);
    } else if (auto *vc = qobject_cast<video::VisualCue *>(target)) {
        if (m_video && vc->currentVoiceId() != 0) m_video->stop(vc->currentVoiceId());
        if (auto *snd = video::VideoCue::audioOf(vc); snd && m_audio && snd->currentVoiceId() != 0)
            m_audio->stop(snd->currentVoiceId(), 0.1);
    } else if (auto *g = qobject_cast<cues::GroupCue *>(target)) {
        m_groupRemaining.remove(g->id());
        for (const auto &id : g->childIds())
            stopTarget(findCue(id, g), depth + 1);
    }
}

// Fire an audio cue's sound — an AudioCue, or a VideoCue's soundtrack (owner
// is then the video cue, for status text). Returns the voice id, 0 if nothing
// played. The cue's currentVoiceId is set either way.
quint64 GoEngine::fireSound(audio::AudioCue *audioCue, const AudioRoute &route,
                            cues::Cue *owner)
{
    if (!m_audio || !audioCue) return 0;
    auto status = [&](const QString &m) { emit statusMessage(m); };
    quint64 vid = 0;
    audioCue->prepare();
    auto file = audioCue->audioFile();
    if (!file) {
        status(tr("GO: no file selected"));
    } else if (file->state() == audio::AudioFile::State::Failed) {
        status(tr("GO: decode failed — %1").arg(file->errorString()));
    } else if (file->state() == audio::AudioFile::State::Empty
               || !file->snapshot()) {
        // No audio decoded yet (a track GO'd before its file had loaded:
        // cold, or a decoder slow to start). This used to report "still
        // decoding" and play nothing, so the cue was silently skipped. Now
        // the GO stands: the track starts as soon as its first audio is in.
        status(tr("GO: loading %1…").arg(nameOf(owner)));
        // A second GO while it's still loading doesn't queue a second copy.
        if (!m_soundWaiting.contains(audioCue)) {
            m_soundWaiting.insert(audioCue);
            waitThenFireSound(audioCue, route, owner, 0);
        }
    } else {
        audio::VoiceParams p;
        p.gainDb         = audioCue->gainDb();
        p.fadeInSeconds  = audioCue->fadeInSeconds();
        p.fadeOutSeconds = audioCue->fadeOutSeconds();
        p.trimInSeconds  = audioCue->trimInSeconds();
        p.trimOutSeconds = audioCue->trimOutSeconds();
        p.pan            = audioCue->pan();
        p.loop           = audioCue->loop();
        p.cuts           = audioCue->cuts();
        p.playEvents     = audioCue->playEvents();
        p.barTimes       = barTimesOf(audioCue);
        // Per-cue effects chain (EQ/comp/reverb/delay) built fresh
        // for this voice from the cue's saved editor rack. Empty =
        // dry. Applied as a stereo insert in the mixer.
        p.effects        = audioCue->buildEffectChain();
        p.outputDeviceId = route.outputDeviceId.isEmpty()
                               ? audioCue->outputDeviceId()
                               : route.outputDeviceId;
        p.gainDb        += route.gainOffsetDb;
        p.mirrorDeviceId = route.mirrorDeviceId;
        p.mirrorGainDb   = route.mirrorGainOffsetDb;
        // Object audio is parked (core/Features.h): with the switch off,
        // every cue plays as a normal stereo cue, whatever its saved flag.
        const bool objectAudio = features::kObjectAudio
                                 && audioCue->objectAudioEnabled();
        // Per-output sends (dB → linear). Object-audio cues
        // don't use this path — channelGains owns routing.
        if (!objectAudio
            && !audioCue->outputGainsDb().isEmpty())
        {
            QList<float> linear;
            linear.reserve(audioCue->outputGainsDb().size());
            for (double db : audioCue->outputGainsDb()) {
                linear.append(float(audio::dbToLinear(db)));
            }
            p.outputGains = std::move(linear);
        }

        // Object Audio: convert (azimuth, elevation, spread) +
        // speaker patch into per-channel gains. If the patch is
        // missing or empty, fall back to legacy stereo pan so
        // the cue still plays — better than silence.
        QList<audio::Speaker> trajSpeakers;
        int                   trajOutChans = 0;
        if (objectAudio && m_workspace) {
            const auto speakers = audio::readSpeakers(
                m_workspace->patches(), audioCue->speakerPatchId());
            const int outChans = m_audio->outputChannelCount(p.outputDeviceId);
            if (!speakers.isEmpty() && outChans > 0) {
                // Initial gains: keyframe @ t=0 if a trajectory
                // exists, otherwise the static cue position.
                double az = audioCue->objectAzimuthDeg();
                double el = audioCue->objectElevationDeg();
                double sp = audioCue->objectSpread();
                if (!audioCue->trajectory().isEmpty()) {
                    const auto s = audioCue->trajectory().sampleAt(0.0);
                    az = s.azimuthDeg;
                    el = s.elevationDeg;
                    sp = s.spread;
                }
                audio::Vbap v(speakers);
                p.channelGains = v.gains(
                    static_cast<float>(az),
                    static_cast<float>(el),
                    static_cast<float>(sp),
                    outChans);
                trajSpeakers = speakers;
                trajOutChans = outChans;
            }
        }

        vid = m_audio->fire(file, p);
        audioCue->setCurrentVoiceId(vid);
        if (!p.playEvents.empty() && vid != 0) notePlayEventsCue(audioCue, vid);
        if (vid != 0) {
            if (m_sentPlayEvents.size() > 64) m_sentPlayEvents.clear();
            m_sentPlayEvents.insert(vid, { p.playEvents, p.barTimes });
        }
        // Vamps edited (added, moved, deleted, undone) while the song plays
        // go to its voice: see onPlayingSoundChanged.
        connect(audioCue, &cues::Cue::changed, this, &GoEngine::onPlayingSoundChanged,
                Qt::UniqueConnection);
        if (vid != 0 && !audioCue->lightTriggers().empty())
            startTriggers(audioCue, owner, vid, 0);
        if (vid != 0
            && objectAudio
            && !audioCue->trajectory().isEmpty()
            && !trajSpeakers.isEmpty()
            && trajOutChans > 0)
        {
            TrajectoryEntry rec;
            rec.cue         = audioCue;
            rec.speakers    = std::move(trajSpeakers);
            rec.outChannels = trajOutChans;
            m_trajectories.insert(vid, std::move(rec));
            if (!m_trajectoryTimer) {
                m_trajectoryTimer = new QTimer(this);
                m_trajectoryTimer->setInterval(33);   // ~30 Hz
                connect(m_trajectoryTimer, &QTimer::timeout,
                        this, &GoEngine::onTrajectoryTick);
            }
            if (!m_trajectoryTimer->isActive()) m_trajectoryTimer->start();
        }
        if (vid == 0) status(tr("GO: audio engine failed — %1")
            .arg(m_audio->lastError()));
        else status(tr("GO: ▶ %1").arg(nameOf(owner)));
    }
    return vid;
}

void GoEngine::waitThenFireSound(audio::AudioCue *audioCue, const AudioRoute &route,
                                 cues::Cue *owner, int waitedMs)
{
    // Check often: decoding delivers its first buffer in tens of ms, and the
    // sooner the voice starts the less late the cue sounds.
    constexpr int kStepMs = 5;
    // Long enough for a slow disk or a big file's decoder to get going; past
    // it something is wrong with the file and the operator needs to know.
    constexpr int kGiveUpMs = 15000;
    QPointer<audio::AudioCue> cue(audioCue);
    QPointer<cues::Cue> who(owner);
    after(kStepMs, [this, cue, who, route, waitedMs] {
        if (!cue || !m_soundWaiting.contains(cue.data())) return;   // stopped / panicked
        auto file = cue->audioFile();
        const bool ready = file && file->snapshot();
        const bool failed = !file || file->state() == audio::AudioFile::State::Failed;
        if (ready || failed) {
            m_soundWaiting.remove(cue.data());
            fireSound(cue, route, who ? who.data() : cue.data());   // plays, or says why not
            return;
        }
        const int waited = waitedMs + kStepMs;
        if (waited >= kGiveUpMs) {
            m_soundWaiting.remove(cue.data());
            emit statusMessage(tr("GO: %1 didn't load in %2 s — check the file")
                                   .arg(nameOf(who ? who.data() : cue.data()))
                                   .arg(kGiveUpMs / 1000));
            return;
        }
        waitThenFireSound(cue, route, who, waited);
    });
}

void GoEngine::doFire(cues::Cue *cue, const AudioRoute &route)
{
    if (!cue) return;
    using namespace quewi;

    auto status = [&](const QString &m) { emit statusMessage(m); };

    // Shared outputs: on the host, a router may send this cue's action to
    // another computer (the pre-wait is already over; follow / continue below
    // still happen here). On a guest running the host's cue, `part` says which
    // half (picture / soundtrack) to run.
    collab::RunPart part = collab::RunPart::All;
    bool routedAway = false;
    if (m_remoteAction) {
        part = m_remotePart;
    } else if (m_router) {
        const auto dests = m_router(cue);
        if (!dests.isEmpty()) {
            bool here = false;
            for (const auto &d : dests) {
                if (d.machine.isNull()) { here = true; part = d.part; continue; }
                if (!m_remoteRunner || !m_remoteRunner(d.machine, cue, d.part)) {
                    here = true;           // unreachable: play it here after all
                    part = collab::RunPart::All;
                }
            }
            routedAway = !here;
        }
    }

    // Dispatch by type. As more cue types come online they hook in here.
    if (routedAway) {
        // Another computer runs it (see above).
    } else if (auto *oscCue = qobject_cast<osc::OscCue *>(cue)) {
        if (m_osc) {
            const auto dv = oscCue->destination();
            osc::Destination dest{
                dv.id, dv.name, dv.host, dv.port,
                static_cast<osc::Destination::Transport>(dv.transport)
            };
            if (m_osc->send(dest, oscCue->buildMessage())) {
                status(tr("GO: %1 → %2:%3 %4")
                    .arg(QString::number(cue->number(), 'f', 2),
                         dest.host, QString::number(dest.port),
                         oscCue->field(QStringLiteral("address")).toString()));
            }
        }
    } else if (auto *audioCue = qobject_cast<audio::AudioCue *>(cue)) {
        fireSound(audioCue, route, cue);
    } else if (auto *lightCue = qobject_cast<lighting::LightCue *>(cue)) {
        if (m_lighting) {
            QHash<int, int> values;
            const auto &chs = lightCue->channels();
            for (auto it = chs.constBegin(); it != chs.constEnd(); ++it) {
                values.insert(it.key(), it.value());
            }
            m_lighting->applyChannels(lightCue->universe(), values);
            status(tr("GO: ⚡ Light U%1").arg(lightCue->universe()));
        }
    } else if (auto *lfadeCue = qobject_cast<lighting::LightFadeCue *>(cue)) {
        auto *target = qobject_cast<lighting::LightCue *>(findCue(lfadeCue->targetId(), cue));
        if (m_lighting && target) {
            QHash<int, int> values;
            const auto &chs = target->channels();
            for (auto it = chs.constBegin(); it != chs.constEnd(); ++it) {
                values.insert(it.key(), it.value());
            }
            m_lighting->fadeChannels(target->universe(), values, lfadeCue->durationSeconds());
            status(tr("Light Fade: U%1 over %2 s")
                .arg(target->universe()).arg(lfadeCue->durationSeconds()));
        }
    } else if (auto *visualCue = qobject_cast<video::VisualCue *>(cue)) {
        const bool doPicture = part != collab::RunPart::Sound;
        const bool doSound   = part != collab::RunPart::Picture;
        if (m_video && doPicture) {
            const auto p = video::voiceParamsFor(*visualCue);
            // Store the live voice id on the cue so the Inspector scrubber
            // can resolve cue -> VideoVoiceId -> VideoLayer to seek/pause.
            visualCue->setCurrentVoiceId(m_video->fire(p));
            status(tr("GO: ▶ %1 on screen %2")
                .arg(nameOf(cue))
                .arg(visualCue->screenIndex()));
        }
        // The soundtrack, through the audio engine like any audio cue (the
        // video player itself is muted).
        if (auto *vc = qobject_cast<video::VideoCue *>(cue); vc && vc->soundEnabled()) {
            if (doSound) fireSound(vc->sound(), route, cue);
        } else if (vc && doPicture && m_video && vc->currentVoiceId() != 0 && !vc->sound()->lightTriggers().empty())
            // Silent video: its triggers follow the picture's clock instead.
            startTriggers(vc->sound(), cue, 0, vc->currentVoiceId());
    } else if (auto *fadeCue = qobject_cast<cues::FadeCue *>(cue)) {
        auto *targetCue   = findCue(fadeCue->targetId(), cue);
        // A gain fade on a video cue fades its soundtrack.
        auto *audioTarget = video::VideoCue::audioOf(targetCue);
        auto *videoTarget = qobject_cast<video::VisualCue *>(targetCue);
        if (m_audio && audioTarget && audioTarget->currentVoiceId() != 0
            && fadeCue->parameter() == QLatin1String("gainDb")) {
            m_audio->fadeGain(audioTarget->currentVoiceId(),
                              fadeCue->targetValue(), fadeCue->durationSeconds());
            status(tr("Fade → %1 dB over %2 s")
                .arg(fadeCue->targetValue()).arg(fadeCue->durationSeconds()));
        } else if (m_video && videoTarget && videoTarget->currentVoiceId() != 0
                   && fadeCue->parameter() == QLatin1String("opacity")) {
            m_video->fadeOpacity(videoTarget->currentVoiceId(),
                                 fadeCue->targetValue(), fadeCue->durationSeconds());
            status(tr("Fade → %1 opacity over %2 s")
                .arg(fadeCue->targetValue(), 0, 'f', 2)
                .arg(fadeCue->durationSeconds()));
        } else {
            status(tr("Fade: target not playing"));
        }
    } else if (qobject_cast<cues::WaitCue *>(cue) != nullptr) {
        status(tr("Wait %1 s")
            .arg(qobject_cast<cues::WaitCue *>(cue)->durationSeconds()));
    } else if (auto *startCue = qobject_cast<cues::StartCue *>(cue)) {
        if (auto *target = findCue(startCue->targetId(), cue)) {
            // If the target is paused, Start resumes it from the pause point
            // rather than firing a fresh voice. Operators expect this — Start
            // after Pause means "go again" not "start over."
            auto *ac = qobject_cast<audio::AudioCue *>(target);
            auto *vc = qobject_cast<video::VisualCue *>(target);
            if (ac && m_audio && ac->currentVoiceId() != 0
                && m_audio->isPaused(ac->currentVoiceId()))
            {
                m_audio->resume(ac->currentVoiceId());
                m_pausedAudio.removeAll(ac->currentVoiceId());
                status(tr("Start (resume) → %1").arg(nameOf(ac)));
            } else if (vc && m_video && vc->currentVoiceId() != 0
                       && m_video->transport(vc->currentVoiceId()).paused) {
                m_video->resume(vc->currentVoiceId());
                m_pausedVideo.removeAll(vc->currentVoiceId());
                if (auto *snd = video::VideoCue::audioOf(vc); snd && m_audio
                    && snd->currentVoiceId() != 0 && m_audio->isPaused(snd->currentVoiceId())) {
                    m_audio->resume(snd->currentVoiceId());
                    m_pausedAudio.removeAll(snd->currentVoiceId());
                }
                status(tr("Start (resume) → %1").arg(nameOf(vc)));
            } else {
                status(tr("Start → %1").arg(nameOf(target)));
                if (m_remoteAction) fireRemoteAction(target->id());   // once, nothing chained
                else fire(target);
            }
        } else {
            status(tr("Start: target not found"));
        }
    } else if (auto *stopCue = qobject_cast<cues::StopCue *>(cue)) {
        // Stops audio, video, or a whole group (it used to handle audio only
        // and report every other target as "not found").
        if (auto *target = findCue(stopCue->targetId(), cue)) {
            stopTarget(target);
            status(tr("Stop → %1").arg(nameOf(target)));
        } else {
            status(tr("Stop: target not found"));
        }
    } else if (auto *gotoCue = qobject_cast<cues::GotoCue *>(cue)) {
        if (auto *target = findCue(gotoCue->targetId(), cue)) {
            emit gotoRequested(target->id());
            status(tr("Goto %1").arg(QString::number(target->number(), 'f', 2)));
        }
    } else if (auto *pauseCue = qobject_cast<cues::PauseCue *>(cue)) {
        // Real pause: the voice keeps its read position and rejoins the mix
        // unchanged when a Start cue targeting it fires.
        auto *target = findCue(pauseCue->targetId(), cue);
        if (auto *ac = qobject_cast<audio::AudioCue *>(target)) {
            if (m_audio && ac->currentVoiceId() != 0
                && m_audio->pause(ac->currentVoiceId())) {
                status(tr("Pause → %1").arg(nameOf(ac)));
            } else {
                status(tr("Pause: target not playing"));
            }
        } else if (auto *vc = qobject_cast<video::VisualCue *>(target)) {
            if (m_video && vc->currentVoiceId() != 0) {
                m_video->pause(vc->currentVoiceId());
                if (auto *snd = video::VideoCue::audioOf(vc); snd && m_audio && snd->currentVoiceId() != 0)
                    m_audio->pause(snd->currentVoiceId());
                status(tr("Pause → %1").arg(nameOf(vc)));
            } else {
                status(tr("Pause: target not playing"));
            }
        } else {
            status(tr("Pause: target not found"));
        }
    } else if (auto *loadCue = qobject_cast<cues::LoadCue *>(cue)) {
        if (auto *ac = qobject_cast<audio::AudioCue *>(findCue(loadCue->targetId(), cue))) {
            ac->prepare();
            status(tr("Load → %1").arg(nameOf(ac)));
        } else {
            status(tr("Load: target not an audio cue"));
        }
    } else if (auto *resetCue = qobject_cast<cues::ResetCue *>(cue)) {
        auto *target = findCue(resetCue->targetId(), cue);
        if (auto *ac = qobject_cast<audio::AudioCue *>(target)) {
            if (m_audio && ac->currentVoiceId() != 0) {
                m_audio->stop(ac->currentVoiceId(), 0.0);
            }
            m_followPending.remove(ac);
            ac->prepare();      // re-decode head so next fire is instant
            status(tr("Reset → %1").arg(nameOf(ac)));
        } else if (target) {
            stopTarget(target);
            status(tr("Reset → %1").arg(nameOf(target)));
        } else {
            status(tr("Reset: target not found"));
        }
    } else if (auto *devamp = qobject_cast<cues::DevampCue *>(cue)) {
        // Devamp = Advance, for one cue: out of its vamp (as the vamp says:
        // end of the pass, next bar or now), on from a hold, past a skip.
        auto *target = findCue(devamp->targetId(), cue);
        // A cue that loops as a whole (Loop on) is a vamp too: Devamp lets
        // it finish this pass and play out, as in QLab.
        auto *snd = target ? video::VideoCue::audioOf(target) : nullptr;
        if (!target) status(tr("Devamp: target not found"));
        else if (advanceCue(target)) {}
        else if (snd && snd->loop() && m_audio && snd->currentVoiceId() != 0) {
            m_audio->setVoiceLoop(snd->currentVoiceId(), false);
            status(tr("Devamp → %1: plays out after this pass").arg(nameOf(target)));
        } else status(tr("Devamp: %1 isn't in a vamp, hold, skip or loop").arg(nameOf(target)));
    } else if (auto *midiCue = qobject_cast<midi::MidiCue *>(cue)) {
        if (m_midi) {
            if (m_midi->sendRaw(midiCue->portName(), midiCue->bytes())) {
                status(tr("MIDI → %1 (%2 bytes)")
                    .arg(midiCue->portName().isEmpty() ? tr("(default)") : midiCue->portName())
                    .arg(midiCue->bytes().size()));
            } else {
                status(tr("MIDI: %1").arg(m_midi->lastError()));
            }
        }
    } else if (auto *mscCue = qobject_cast<midi::MscCue *>(cue)) {
        if (m_midi) {
            if (m_midi->sendMsc(mscCue->portName(),
                                static_cast<quint8>(mscCue->deviceId()),
                                static_cast<quint8>(mscCue->commandFormat()),
                                static_cast<quint8>(mscCue->command()),
                                mscCue->buildPayload())) {
                status(tr("MSC → device %1, cmd 0x%2")
                    .arg(mscCue->deviceId())
                    .arg(mscCue->command(), 2, 16, QChar('0')));
            } else {
                status(tr("MSC: %1").arg(m_midi->lastError()));
            }
        }
    } else if (auto *groupCue = qobject_cast<cues::GroupCue *>(cue)) {
        const auto kids = groupCue->childIds();
        const auto offs = groupCue->childOffsets();

        // Resolve which children this GO will actually fire, and register the
        // group as running BEFORE firing any of them, so a child that finishes
        // instantly is still counted. The group finishes (cueFinished → an
        // auto-follow group continues) when the last of them finishes.
        QList<cues::Cue *> toFire;   // in fire order
        switch (groupCue->mode()) {
        case cues::GroupCue::Mode::Parallel:
        case cues::GroupCue::Mode::Sequential:
        case cues::GroupCue::Mode::Timeline:
            for (const auto &id : kids)
                if (auto *c = findCue(id, groupCue); c && c->isArmed()) toFire.append(c);
            break;
        case cues::GroupCue::Mode::StartFirst:
            if (!kids.isEmpty())
                if (auto *c = findCue(kids.first(), groupCue); c && c->isArmed())
                    toFire.append(c);
            break;
        case cues::GroupCue::Mode::StartRandom:
            if (!kids.isEmpty()) {
                const int idx = QRandomGenerator::global()->bounded(kids.size());
                if (auto *c = findCue(kids[idx], groupCue); c && c->isArmed())
                    toFire.append(c);
                status(tr("Group ▶ random child %1/%2").arg(idx + 1).arg(kids.size()));
            }
            break;
        }
        QSet<core::CueId> running;
        for (auto *c : toFire) running.insert(c->id());
        m_groupRemaining.insert(groupCue->id(), running);
        if (running.isEmpty()) {
            // Nothing to run → the group is done straight away.
            QPointer<cues::Cue> safe(groupCue);
            after(0, [this, safe] {
                if (safe) { m_groupRemaining.remove(safe->id()); emit cueFinished(safe.data()); }
            });
        }

        switch (groupCue->mode()) {
        case cues::GroupCue::Mode::Parallel:
            status(tr("Group ▶ %1 children (parallel)").arg(toFire.size()));
            for (auto *c : toFire) fire(c);
            break;
        case cues::GroupCue::Mode::Sequential: {
            status(tr("Group ▶ %1 children (sequential)").arg(toFire.size()));
            double delay = 0.0;
            const double step = std::max(0.0, groupCue->stepInterval());
            for (auto *child : toFire) {
                if (delay <= 0.0) {
                    fire(child);
                } else {
                    QPointer<cues::Cue> guard(child);
                    after(static_cast<int>(delay * 1000.0),
                          [this, guard] { if (guard) fire(guard); });
                }
                delay += step;
            }
            break;
        }
        case cues::GroupCue::Mode::StartFirst:
            if (!toFire.isEmpty()) {
                status(tr("Group ▶ first child"));
                fire(toFire.first());
            }
            break;
        case cues::GroupCue::Mode::StartRandom:
            if (!toFire.isEmpty()) fire(toFire.first());
            break;
        case cues::GroupCue::Mode::Timeline: {
            status(tr("Group ▶ %1 children (timeline)").arg(toFire.size()));
            for (auto *child : toFire) {
                const int i = kids.indexOf(child->id());
                const double off = (i >= 0 && i < offs.size()) ? std::max(0.0, offs[i]) : 0.0;
                if (off <= 0.0) {
                    fire(child);
                } else {
                    QPointer<cues::Cue> guard(child);
                    after(static_cast<int>(off * 1000.0),
                          [this, guard] { if (guard) fire(guard); });
                }
            }
            break;
        }
        }
    } else {
        status(tr("GO: %1 %2")
            .arg(QString::number(cue->number(), 'f', 2), cue->name()));
    }

    // A cue run on the host's behalf: nothing past its own action. The host
    // owns cueFired, finishing, continue and follow.
    if (m_remoteAction) return;

    emit cueFired(cue);

    // Schedule cueFinished emission. Audio + Video cues finish when
    // their engine's voiceFinished fires (handled by MainWindow); groups
    // finish when their last child does (noteChildFinished); everything
    // else either has a known duration or is "instant" (the cue's effect IS
    // the GO press, so emit on the next event-loop turn so OSC subscribers
    // see fired→finished in order). Tracked, so a panic cancels them.
    double finishedDelay = -1.0;
    if (auto *lf = qobject_cast<lighting::LightFadeCue *>(cue)) {
        finishedDelay = lf->durationSeconds();
    } else if (auto *fc = qobject_cast<cues::FadeCue *>(cue)) {
        finishedDelay = fc->durationSeconds();
    } else if (auto *wc = qobject_cast<cues::WaitCue *>(cue)) {
        finishedDelay = wc->durationSeconds();
    } else if (qobject_cast<cues::MemoCue *>(cue)
            || qobject_cast<osc::OscCue *>(cue)
            || qobject_cast<midi::MidiCue *>(cue)
            || qobject_cast<midi::MscCue *>(cue)
            || qobject_cast<cues::TargetingCue *>(cue)
            || qobject_cast<lighting::LightCue *>(cue)) {
        finishedDelay = 0.0;   // instant
    }
    if (finishedDelay >= 0.0) {
        QPointer<cues::Cue> safe(cue);
        after(int(finishedDelay * 1000.0), [this, safe] {
            if (safe) emit cueFinished(safe.data());
        });
    }

    // Continue logic. Wait cues fold their duration into the chain delay.
    double waitExtra = 0.0;
    if (auto *w = qobject_cast<cues::WaitCue *>(cue)) waitExtra = w->durationSeconds();

    switch (cue->continueMode()) {
    case cues::ContinueMode::DoNotContinue:
        break;
    case cues::ContinueMode::AutoContinue:
        // Fire the NEXT cue once this cue has started, after its post-wait
        // (QLab semantics, and what the docs have always said; with the
        // default post-wait of 0 that's immediate). A Wait cue folds its
        // duration in, so Wait + AutoContinue still waits it out.
        scheduleContinue(cue, waitExtra + std::max(0.0, cue->postWait()));
        break;
    case cues::ContinueMode::AutoFollow:
        // Defer: the next cue fires only when THIS cue's action finishes.
        // Mark it pending; onCueFinishedFollow (instant/duration cues and
        // groups) or on{Audio,Video}VoiceFinishedNatural (a track reaching
        // its end) does the actual continue, then post-wait. cancelAll()
        // clears the set so a panic mid-cue never advances.
        m_followPending.insert(cue);
        break;
    }
}

// ── Shared outputs ─────────────────────────────────────────────────────

void GoEngine::setRouter(Router router, RemoteRunner runner)
{
    m_router = std::move(router);
    m_remoteRunner = std::move(runner);
}

bool GoEngine::fireRemoteAction(const QUuid &cueId, collab::RunPart part)
{
    auto *cue = findCue(cueId);
    if (!cue) {
        qWarning("GoEngine: the host asked to run a cue this copy doesn't have (%s)",
                 qPrintable(cueId.toString()));
        return false;
    }
    if (m_fireDepth >= kMaxFireDepth) return false;
    const bool prevAction = m_remoteAction;
    const auto prevPart = m_remotePart;
    m_remoteAction = true;
    m_remotePart = part;
    m_remoteRun.insert(cueId);
    ++m_fireDepth;
    doFire(cue, {});
    --m_fireDepth;
    m_remoteAction = prevAction;
    m_remotePart = prevPart;
    return true;
}

QList<QUuid> GoEngine::remotePlayingIds()
{
    QList<QUuid> out;
    const QSet<quint64> audio = activeAudioVoiceIds();
    QSet<quint64> video;
    if (m_video) for (const auto id : m_video->activeVoiceIds()) video.insert(id);
    for (auto it = m_remoteRun.begin(); it != m_remoteRun.end();) {
        auto *cue = findCue(*it);
        bool alive = false;
        if (cue) {
            if (auto *ac = qobject_cast<audio::AudioCue *>(cue))
                alive = (ac->currentVoiceId() != 0 && audio.contains(ac->currentVoiceId()))
                        || m_soundWaiting.contains(ac);
            else if (auto *vc = qobject_cast<video::VisualCue *>(cue)) {
                alive = vc->currentVoiceId() != 0 && video.contains(vc->currentVoiceId());
                if (auto *snd = video::VideoCue::audioOf(vc))
                    alive = alive || (snd->currentVoiceId() != 0 && audio.contains(snd->currentVoiceId()))
                            || m_soundWaiting.contains(snd);
            }
        }
        if (alive) { out.append(*it); ++it; }
        else it = m_remoteRun.erase(it);
    }
    std::sort(out.begin(), out.end());
    return out;
}

void GoEngine::applyTransport(const QString &what, double seconds)
{
    const bool prev = m_applyingTransport;
    m_applyingTransport = true;
    if (what == QLatin1String("panic"))        cancelAll(seconds > 0.0 ? seconds : 0.05);
    else if (what == QLatin1String("fadeAll")) fadeAll(seconds > 0.0 ? seconds : 3.0);
    else if (what == QLatin1String("pause"))   pauseAll();
    else if (what == QLatin1String("resume"))  resumeAll();
    else if (what == QLatin1String("fadePause"))  fadeOutAndPause(seconds > 0.0 ? seconds : m_fadePauseSeconds);
    else if (what == QLatin1String("fadeResume")) fadeInAndResume(seconds > 0.0 ? seconds : m_fadePauseSeconds);
    m_applyingTransport = prev;
}

void GoEngine::noteRemoteFinished(const QUuid &cueId)
{
    if (auto *cue = findCue(cueId)) emit cueFinished(cue);
}

void GoEngine::scheduleContinue(cues::Cue *cue, double delaySeconds)
{
    auto *next = nextCueAfter(cue);
    if (!next) return;
    QPointer<cues::Cue> guard(next);
    // Even a zero-delay continue goes through the event loop rather than
    // calling fire() inline: a list of all-auto-follow zero-wait cues would
    // otherwise recurse for the whole list on one stack frame, and a cue that
    // GOTOs backward into such a chain would hang the UI synchronously.
    after(static_cast<int>(delaySeconds * 1000.0), [this, guard] {
        if (guard) fire(guard);
    });
}

// ── Panic / Fade All / Pause ───────────────────────────────────────────

void GoEngine::cancelScheduling()
{
    for (auto *t : m_pending) { t->stop(); t->deleteLater(); }
    m_pending.clear();
    m_frozenTimers.clear();
    // Disarm every pending auto-follow so a late cueFinished or
    // voiceFinishedNatural arriving after the cancel can't advance.
    m_followPending.clear();
    m_groupRemaining.clear();
    m_soundWaiting.clear();
}

void GoEngine::clearPauseState()
{
    const bool was = m_paused;
    m_paused = false;
    m_pausedAudio.clear();
    m_pausedVideo.clear();
    m_frozenTimers.clear();
    clearFadePause();
    if (was) emit pausedChanged(false);
}

void GoEngine::cancelAll(double fadeOutSeconds)
{
    if (m_transportFwd && !m_applyingTransport) m_transportFwd(QStringLiteral("panic"), fadeOutSeconds);
    m_remoteRun.clear();
    cancelScheduling();
    clearPauseState();
    if (m_audio)    m_audio->stopAll(fadeOutSeconds);
    if (m_lighting) m_lighting->blackout();
    if (m_video)    m_video->stopAll();
    m_trajectories.clear();
    if (m_trajectoryTimer) m_trajectoryTimer->stop();
    // Panic sends nothing more to the lighting desk, not even range exits.
    m_triggerRuns.clear();
    if (m_triggerTimer) m_triggerTimer->stop();
}

void GoEngine::fadeAll(double seconds)
{
    if (m_transportFwd && !m_applyingTransport) m_transportFwd(QStringLiteral("fadeAll"), seconds);
    cancelScheduling();
    clearPauseState();
    if (m_audio)    m_audio->stopAll(seconds);
    if (m_lighting) m_lighting->fadeOutAll(seconds);
    if (m_video)    m_video->fadeOutAll(seconds);
}

void GoEngine::pauseAll()
{
    if (m_paused) return;
    // A plain Pause in the middle of a fade-out: the ramp is over, so what is
    // paused now counts as fade-paused (Resume will fade it back up).
    if (m_fadeOut) {
        m_fadeOut = false;
        m_fadePaused = true;
        if (m_fadeTimer) m_fadeTimer->stop();
    }
    if (m_transportFwd && !m_applyingTransport) m_transportFwd(QStringLiteral("pause"), 0.0);
    m_paused = true;
    if (m_audio) {
        for (const auto &av : m_audio->activeVoices()) {
            if (!m_audio->isPaused(av.id) && m_audio->pause(av.id))
                m_pausedAudio.append(av.id);
        }
    }
    if (m_video) {
        for (const auto id : m_video->activeVoiceIds()) {
            const auto t = m_video->transport(id);
            if (t.valid && !t.paused) {
                m_video->pause(id);
                m_pausedVideo.append(id);
            }
        }
    }
    // Freeze the clock: every pre-wait, continue, wait duration and group
    // step stops where it is and resumes with exactly the time it had left.
    for (auto *t : m_pending) {
        if (t->isActive()) {
            m_frozenTimers.insert(t, t->remainingTime());
            t->stop();
        }
    }
    emit pausedChanged(true);
}

void GoEngine::resumeAll()
{
    if (m_fadeOut || m_fadePaused) { fadeInAndResume(m_fadePauseSeconds); return; }
    resumeNow();
}

void GoEngine::resumeNow()
{
    if (!m_paused) return;
    if (m_transportFwd && !m_applyingTransport) m_transportFwd(QStringLiteral("resume"), 0.0);
    if (m_audio) for (const auto id : m_pausedAudio) m_audio->resume(id);
    if (m_video) for (const auto id : m_pausedVideo) m_video->resume(id);
    for (auto it = m_frozenTimers.constBegin(); it != m_frozenTimers.constEnd(); ++it)
        if (m_pending.contains(it.key())) it.key()->start(std::max(0, it.value()));
    m_paused = false;
    m_pausedAudio.clear();
    m_pausedVideo.clear();
    m_frozenTimers.clear();
    emit pausedChanged(false);
}

// ── Fade & Pause ───────────────────────────────────────────────────────

namespace { constexpr double kFadeSilenceDb = -120.0; }

void GoEngine::fadeOutAndPause(double seconds)
{
    if (m_fadeOut || m_fadePaused || m_paused) return;
    seconds = std::max(0.05, seconds);
    if (m_transportFwd && !m_applyingTransport) m_transportFwd(QStringLiteral("fadePause"), seconds);
    if (!m_fadeTimer) {
        m_fadeTimer = new QTimer(this);
        m_fadeTimer->setSingleShot(true);
        connect(m_fadeTimer, &QTimer::timeout, this, &GoEngine::onFadeTimer);
    }
    m_fadeIn = false;   // (ramping up when pressed: the levels stay remembered)
    if (m_audio) {
        for (const auto &av : m_audio->activeVoices()) {
            if (m_audio->isPaused(av.id)) continue;
            if (!m_fadeLevels.contains(av.id)) m_fadeLevels.insert(av.id, av.gainDb);
            m_audio->fadeGain(av.id, kFadeSilenceDb, seconds);
        }
    }
    m_fadeOut = true;
    m_fadeTimer->start(int(seconds * 1000.0) + 30);
    emit fadePauseChanged(true);
}

void GoEngine::fadeInAndResume(double seconds)
{
    if (!m_fadeOut && !m_fadePaused) { resumeNow(); return; }
    seconds = std::max(0.05, seconds);
    if (m_transportFwd && !m_applyingTransport) m_transportFwd(QStringLiteral("fadeResume"), seconds);
    if (m_fadeTimer) m_fadeTimer->stop();
    m_fadeOut = false;
    m_fadePaused = false;
    if (m_paused) {
        const bool prev = m_applyingTransport;
        m_applyingTransport = true;      // "fadeResume" already went out; not "resume" too
        resumeNow();
        m_applyingTransport = prev;
    }
    if (m_audio) {
        QSet<quint64> alive;
        for (const auto &av : m_audio->activeVoices()) alive.insert(av.id);
        for (auto it = m_fadeLevels.constBegin(); it != m_fadeLevels.constEnd(); ++it)
            if (alive.contains(it.key())) m_audio->fadeGain(it.key(), it.value(), seconds);
    }
    m_fadeIn = true;
    if (!m_fadeTimer) {
        m_fadeTimer = new QTimer(this);
        m_fadeTimer->setSingleShot(true);
        connect(m_fadeTimer, &QTimer::timeout, this, &GoEngine::onFadeTimer);
    }
    m_fadeTimer->start(int(seconds * 1000.0) + 30);
    emit fadePauseChanged(false);
}

void GoEngine::onFadeTimer()
{
    if (m_fadeIn) {                 // the ramp back up is done
        m_fadeIn = false;
        m_fadeLevels.clear();
        return;
    }
    if (!m_fadeOut) return;
    m_fadeOut = false;
    // Everything ended by itself during the ramp and nothing is waiting:
    // there is nothing to pause, so drop the state instead of a pointless Pause.
    const bool anyAudio = m_audio && !m_audio->activeVoices().isEmpty();
    const bool anyVideo = m_video && !m_video->activeVoiceIds().isEmpty();
    if (!anyAudio && !anyVideo && m_pending.isEmpty()) {
        m_fadeLevels.clear();
        emit fadePauseChanged(false);
        return;
    }
    m_fadePaused = true;
    const bool prev = m_applyingTransport;
    m_applyingTransport = true;     // the guests were told "fadePause", not "pause"
    pauseAll();
    m_applyingTransport = prev;
}

void GoEngine::clearFadePause()
{
    const bool was = m_fadeOut || m_fadePaused;
    m_fadeOut = m_fadePaused = m_fadeIn = false;
    m_fadeLevels.clear();
    if (m_fadeTimer) m_fadeTimer->stop();
    if (was) emit fadePauseChanged(false);
}

// ── Auto-follow / group completion ─────────────────────────────────────

void GoEngine::tryFollow(cues::Cue *cue)
{
    // remove() returns true only if the cue is still armed — cancelAll() (a
    // panic) empties the set, so a follow can't fire after a stop.
    if (cue && m_followPending.remove(cue))
        scheduleContinue(cue, cue->postWait());
}

void GoEngine::noteChildFinished(cues::Cue *child)
{
    if (!child || m_groupRemaining.isEmpty()) return;
    QList<core::CueId> done;
    for (auto it = m_groupRemaining.begin(); it != m_groupRemaining.end(); ) {
        if (it.value().remove(child->id()) && it.value().isEmpty()) {
            done.append(it.key());
            it = m_groupRemaining.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto &gid : done) {
        QPointer<cues::Cue> safe(findCue(gid, child));
        after(0, [this, safe] { if (safe) emit cueFinished(safe.data()); });
    }
}

void GoEngine::onCueFinishedFollow(cues::Cue *cue)
{
    tryFollow(cue);
    noteChildFinished(cue);
}

void GoEngine::onAudioVoiceFinishedNatural(quint64 voiceId)
{
    if (!m_workspace) return;
    for (const auto &list : m_workspace->cueLists())
        for (int i = 0; i < list->cueCount(); ++i)
            if (auto *ac = qobject_cast<audio::AudioCue *>(list->cueAt(i)))
                if (ac->currentVoiceId() == voiceId) {
                    if (m_remoteRun.remove(ac->id())) emit remoteCueFinished(ac->id());
                    tryFollow(ac);
                    noteChildFinished(ac);
                    return;
                }
}

void GoEngine::onVideoVoiceFinishedNatural(quint64 voiceId)
{
    if (!m_workspace) return;
    for (const auto &list : m_workspace->cueLists())
        for (int i = 0; i < list->cueCount(); ++i)
            if (auto *vc = qobject_cast<video::VisualCue *>(list->cueAt(i)))
                if (vc->currentVoiceId() == voiceId) {
                    if (m_remoteRun.remove(vc->id())) emit remoteCueFinished(vc->id());
                    tryFollow(vc);
                    noteChildFinished(vc);
                    return;
                }
}

QSet<quint64> GoEngine::activeAudioVoiceIds() const
{
    QSet<quint64> ids;
    if (!m_audio) return ids;
    const auto voices = m_audio->activeVoices();
    ids.reserve(voices.size());
    for (const auto &v : voices) ids.insert(v.id);
    return ids;
}

// ── Lighting triggers ─────────────────────────────────────────────────────

void GoEngine::setTriggersArmed(bool armed)
{
    if (m_triggersArmed == armed) return;
    m_triggersArmed = armed;
    QSettings().setValue(QStringLiteral("triggers/armed"), armed);
    emit statusMessage(armed ? tr("Lighting triggers armed") : tr("Lighting triggers disarmed"));
    emit triggersArmedChanged(armed);
}

void GoEngine::startTriggers(audio::AudioCue *sound, cues::Cue *owner,
                             quint64 audioVoice, quint64 videoVoice)
{
    TriggerRun run;
    run.sound = sound;
    run.owner = owner;
    run.audioVoice = audioVoice;
    run.videoVoice = videoVoice;
    // The voice starts at the trim-in — a silent video's picture too (its In
    // point is the sound's trim): anything sitting right there goes out with
    // the GO.
    const double startPos = sound->trimInSeconds();
    const auto events = run.tracker.begin(sound->lightTriggers(), startPos);
    run.wall.start();
    run.sinceTick.start();
    m_triggerRuns.push_back(std::move(run));
    sendTriggerEvents(m_triggerRuns.back(), events);

    if (!m_triggerTimer) {
        m_triggerTimer = new QTimer(this);
        m_triggerTimer->setTimerType(Qt::PreciseTimer);
        m_triggerTimer->setInterval(10);
        connect(m_triggerTimer, &QTimer::timeout, this, &GoEngine::onTriggerTick);
    }
    if (!m_triggerTimer->isActive()) m_triggerTimer->start();
}

void GoEngine::onTriggerTick()
{
    QHash<quint64, audio::ActiveVoice> voices;
    if (m_audio) {
        for (const auto &av : m_audio->activeVoices()) voices.insert(av.id, av);
    }

    // Index loop: sending can fire cues, which can start new runs (and
    // reallocate the vector), so nothing holds a reference across a send.
    for (size_t i = 0; i < m_triggerRuns.size(); ) {
        auto &run = m_triggerRuns[i];
        if (!run.sound) {
            m_triggerRuns.erase(m_triggerRuns.begin() + std::ptrdiff_t(i));
            continue;
        }
        bool alive = false, paused = false;
        double pos = 0.0, loopStart = 0.0, loopEnd = -1.0;
        if (run.audioVoice != 0) {
            const auto it = voices.constFind(run.audioVoice);
            if (it != voices.constEnd()) {
                alive  = true;
                pos    = it->positionSeconds;
                paused = m_audio->isPaused(run.audioVoice);
                if (it->loop) {
                    loopStart = run.sound->trimInSeconds();
                    loopEnd   = it->durationSeconds;
                }
                // In a vamp or repeat: going back to its start is the loop,
                // so the lighting inside it plays again every pass.
                using PS = audio::ActiveVoice::PlayState;
                const auto &ev = run.sound->playEvents();
                if ((it->playState == PS::Vamping || it->playState == PS::Repeating
                     || it->playState == PS::Leaving)
                    && it->playEventIndex >= 0 && it->playEventIndex < int(ev.size())) {
                    loopStart = ev[size_t(it->playEventIndex)].start;
                    loopEnd   = ev[size_t(it->playEventIndex)].end;
                }
            }
        } else if (m_video) {
            const auto t = m_video->transport(run.videoVoice);
            if (t.valid) {
                alive  = true;
                pos    = t.posMs / 1000.0;
                paused = t.paused;
                if (t.looping && t.durMs > 0) {
                    // A trimmed video loops between its In and Out points.
                    loopStart = run.sound->trimInSeconds();
                    const double out = run.sound->trimOutSeconds();
                    loopEnd = out > 0.0 ? std::min(out, t.durMs / 1000.0) : t.durMs / 1000.0;
                }
            }
        }

        if (!alive) {
            auto finished = std::move(m_triggerRuns[i]);
            m_triggerRuns.erase(m_triggerRuns.begin() + std::ptrdiff_t(i));
            sendTriggerEvents(finished, finished.tracker.stop(finished.sound->lightTriggers()));
            continue;
        }
        const double wall = run.wall.restart() / 1000.0;
        run.paused = paused;
        run.sinceTick.restart();
        if (!paused) {
            const auto events = run.tracker.advance(run.sound->lightTriggers(),
                                                    pos, loopStart, loopEnd, wall,
                                                    &run.sound->cuts());
            sendTriggerEvents(run, events);
        }
        ++i;
    }

    if (m_triggerRuns.empty() && m_triggerTimer) m_triggerTimer->stop();
}

bool GoEngine::PlayingEvent::advanceable() const
{
    using PS = audio::ActiveVoice::PlayState;
    return state == PS::Holding || state == PS::Vamping || state == PS::InSkip;
}

QString GoEngine::PlayingEvent::describe() const
{
    using PS = audio::ActiveVoice::PlayState;
    const QString name = event.name.isEmpty() ? QString() : QStringLiteral(" “%1”").arg(event.name);
    switch (state) {
    case PS::Holding:   return GoEngine::tr("Holding%1 — Advance to go on").arg(name);
    case PS::Vamping:   return GoEngine::tr("Vamping%1 (pass %2) — Advance to go on").arg(name).arg(pass + 1);
    case PS::Leaving:   return event.exit == audio::PlayEvent::Exit::EndOfPass
                            ? GoEngine::tr("Leaving the vamp%1 at the end of this pass").arg(name)
                            : GoEngine::tr("Leaving the vamp%1").arg(name);
    case PS::Repeating: return GoEngine::tr("Repeat%1: pass %2 of %3").arg(name).arg(pass + 1).arg(event.count);
    case PS::InSkip:    return GoEngine::tr("In a skip%1 — Advance jumps to its end").arg(name);
    case PS::Normal:
        return GoEngine::tr("Next: %1%2 in %3 s").arg(event.kindName(), name)
            .arg(QString::number(std::max(0.0, inSeconds), 'f', 0));
    }
    return {};
}

// Bar lines of a song (seconds), for a vamp that exits "at the next bar".
std::vector<double> GoEngine::barTimesOf(const audio::AudioCue *c)
{
    std::vector<double> out;
    if (!c || c->playEvents().empty()) return out;
    const auto &g = c->beatGrid();
    if (!g.isSet()) return out;
    const double bar = g.beatLength() * g.beatsPerBar;
    const auto f = c->audioFile();
    const double to = (f && f->durationSeconds() > 0.0) ? f->durationSeconds() : 3600.0;
    for (double t = g.firstBeat; t <= to && bar > 0.0; t += bar) out.push_back(t);
    return out;
}

void GoEngine::notePlayEventsCue(audio::AudioCue *c, quint64 voice)
{
    // Drop what's gone: deleted cues, this voice's old entry, and (once the
    // list has grown) voices that have finished.
    QSet<quint64> live;
    const bool prune = m_withPlayEvents.size() >= 16 && m_audio;
    if (prune) for (const auto &av : m_audio->activeVoices()) live.insert(av.id);
    m_withPlayEvents.erase(std::remove_if(m_withPlayEvents.begin(), m_withPlayEvents.end(),
                                          [&](const PlayEventsVoice &o) {
                                              return !o.cue || o.voice == voice
                                                  || (prune && !live.contains(o.voice));
                                          }), m_withPlayEvents.end());
    m_withPlayEvents.push_back({c, voice});
}

// A song that has been fired changed. If it's playing and its vamps / holds
// / skips (or its bar lines) are no longer what its voice has, the voice
// takes the new ones — so a vamp deleted in the editor stops looping, one
// added ahead of the playhead will happen, and Advance always acts on what
// the operator sees. (The voice used to keep the set it started with: a
// deleted vamp went on looping with nothing left to Advance.)
void GoEngine::onPlayingSoundChanged()
{
    auto *c = qobject_cast<audio::AudioCue *>(sender());
    if (!c || !m_audio) return;
    // Every voice of it that's still about: the current one, and older
    // ones from a GO while it was already playing.
    QList<quint64> voices;
    if (c->currentVoiceId() != 0) voices.append(c->currentVoiceId());
    for (const auto &e : m_withPlayEvents)
        if (e.cue == c && !voices.contains(e.voice)) voices.append(e.voice);
    if (voices.isEmpty()) return;
    const auto bars = barTimesOf(c);
    for (const quint64 vid : voices) {
        const auto sent = m_sentPlayEvents.constFind(vid);
        if (sent != m_sentPlayEvents.constEnd()
            && sent->first == c->playEvents() && sent->second == bars) continue;
        if (!m_audio->setVoicePlayEvents(vid, c->playEvents(), bars)) continue;
        if (m_sentPlayEvents.size() > 64) m_sentPlayEvents.clear();
        m_sentPlayEvents.insert(vid, { c->playEvents(), bars });
        if (!c->playEvents().empty()
            && std::none_of(m_withPlayEvents.begin(), m_withPlayEvents.end(),
                            [vid](const PlayEventsVoice &e) { return e.voice == vid; }))
            notePlayEventsCue(c, vid);
    }
}

std::vector<GoEngine::PlayingEvent> GoEngine::playingEvents() const
{
    std::vector<PlayingEvent> out;
    if (!m_audio || m_withPlayEvents.empty()) return out;
    QHash<quint64, audio::ActiveVoice> voices;
    for (const auto &av : m_audio->activeVoices()) voices.insert(av.id, av);
    for (auto it = m_withPlayEvents.rbegin(); it != m_withPlayEvents.rend(); ++it) {   // newest first
        audio::AudioCue *c = it->cue;
        if (!c || it->voice == 0) continue;
        const auto v = voices.constFind(it->voice);
        if (v == voices.constEnd()) continue;
        const auto &ev = c->playEvents();
        PlayingEvent p;
        p.cue = c;
        p.voice = v->id;
        p.state = v->playState;
        p.pass = v->playPass;
        if (v->playState == audio::ActiveVoice::PlayState::Normal) {
            // Playing on: the next vamp / hold / skip ahead, if any.
            const audio::PlayEvent *next = nullptr;
            for (const auto &e : ev)
                if (e.kind != audio::PlayEvent::Kind::Marker && e.start > v->positionSeconds + 0.01) {
                    next = &e;
                    break;
                }
            if (!next) continue;
            p.event = *next;
            p.inSeconds = (next->start - v->positionSeconds)
                        - audio::cutSecondsBetween(c->cuts(), v->positionSeconds, next->start);
        } else {
            if (v->playEventIndex < 0 || v->playEventIndex >= int(ev.size())) continue;
            p.event = ev[size_t(v->playEventIndex)];
        }
        out.push_back(p);
    }
    using PS = audio::ActiveVoice::PlayState;
    auto rank = [](PS s) {
        switch (s) {
        case PS::Holding: return 0;
        case PS::Vamping: return 1;
        case PS::InSkip:  return 2;
        default:          return 3;
        }
    };
    std::stable_sort(out.begin(), out.end(),
                     [&](const PlayingEvent &a, const PlayingEvent &b) { return rank(a.state) < rank(b.state); });
    return out;
}

bool GoEngine::advance()
{
    for (const auto &p : playingEvents()) {
        if (!p.advanceable() || !p.cue) continue;
        m_audio->advance(p.voice);
        using PS = audio::ActiveVoice::PlayState;
        const QString what = p.state == PS::Holding ? tr("on from the hold")
                           : p.state == PS::InSkip  ? tr("to the end of the skip")
                           : p.event.exit == audio::PlayEvent::Exit::Now ? tr("out of the vamp")
                           : p.event.exit == audio::PlayEvent::Exit::NextBar ? tr("out of the vamp at the next bar")
                                                                             : tr("out of the vamp at the end of this pass");
        emit statusMessage(tr("Advance → %1 %2").arg(nameOf(p.cue), what));
        return true;
    }
    emit statusMessage(tr("Advance: nothing is vamping, holding or in a skip"));
    return false;
}

bool GoEngine::advanceCue(cues::Cue *cue)
{
    if (!cue || !m_audio) return false;
    // A group: every song in it that's waiting.
    if (auto *g = qobject_cast<cues::GroupCue *>(cue)) {
        bool any = false;
        for (const auto &id : g->childIds())
            if (auto *child = findCue(id, g); child && child != cue) any = advanceCue(child) || any;
        return any;
    }
    // A video cue's vamps belong to its soundtrack.
    const cues::Cue *sound = video::VideoCue::audioOf(cue);
    for (const auto &p : playingEvents())
        if ((p.cue == cue || (sound && p.cue == sound)) && p.advanceable()) {
            m_audio->advance(p.voice);
            emit statusMessage(tr("Advance → %1").arg(nameOf(cue)));
            return true;
        }
    return false;
}

std::vector<GoEngine::UpcomingTrigger> GoEngine::upcomingTriggers(int max) const
{
    std::vector<UpcomingTrigger> out;
    for (const auto &run : m_triggerRuns) {
        if (!run.sound || !run.owner) continue;
        const auto &t = run.sound->lightTriggers();
        const double drift = run.paused ? 0.0 : run.sinceTick.elapsed() / 1000.0;
        const double pos = run.tracker.position() + drift;
        const double outPt = run.sound->trimOutSeconds();
        for (const auto &e : audio::upcomingEdges(t, pos, &run.sound->cuts(),
                                                  outPt > 0.0 ? outPt : -1.0, max)) {
            const auto &x = t[size_t(e.index)];
            UpcomingTrigger u;
            u.owner = run.owner;
            u.triggerId = x.id;
            u.name = x.name;
            u.does = (e.exit ? x.exit : x.enter).summary();
            u.inSeconds = e.in;
            u.exit = e.exit;
            u.paused = run.paused;
            out.push_back(std::move(u));
        }
    }
    std::sort(out.begin(), out.end(), [](const UpcomingTrigger &a, const UpcomingTrigger &b) {
        return a.inSeconds < b.inSeconds;
    });
    if (max >= 0 && int(out.size()) > max) out.resize(size_t(max));
    return out;
}

void GoEngine::sendTriggerEvents(TriggerRun &run, const std::vector<audio::TriggerEvent> &events)
{
    if (events.empty() || !run.sound) return;
    // Copy what we need first: sending can fire cues that start new runs
    // and reallocate m_triggerRuns (which may hold `run`).
    const audio::LightTriggers triggers = run.sound->lightTriggers();
    const QPointer<cues::Cue> owner = run.owner;
    for (const auto &e : events) {
        if (e.index < 0 || e.index >= int(triggers.size())) continue;
        const auto &t = triggers[size_t(e.index)];
        const auto &action = e.exit ? t.exit : t.enter;
        if (!m_triggersArmed || action.isNone()) continue;
        sendTriggerAction(action, owner.data());
        emit triggerFired(owner.data(), t.id, t.name, e.exit);
    }
}

bool GoEngine::sendDeskAction(const audio::TriggerAction &a)
{
    return sendDeskAction(a, core::LightingDesk::load());
}

bool GoEngine::sendDeskAction(const audio::TriggerAction &a, const core::LightingDesk &desk)
{
    QString why;
    const auto sends = audio::deskSends(desk, a, &why);
    if (sends.empty()) {
        emit statusMessage(tr("Trigger: %1").arg(why));
        return false;
    }
    const osc::Destination dest{QStringLiteral("lighting-desk"), desk.typeName(),
                                desk.host, quint16(desk.port), osc::Destination::Udp};
    // One send, now or later. Delayed ones are bump releases: a plain timer,
    // not after(), so a Panic can't cancel a release and leave a sub stuck on.
    auto sendOne = [this, dest, desk](const audio::DeskSend &x) {
        if (x.type == audio::DeskSend::Type::Msc) {
            if (m_midi) m_midi->sendMsc(desk.midiPort, quint8(desk.mscDeviceId), 0x01,
                                        quint8(x.mscCommand), x.mscPayload);
            return;
        }
        if (!m_osc) return;
        osc::Message m;
        m.address = x.address;
        for (const auto &v : x.args) {
            if (v.typeId() == QMetaType::QString) m.args.push_back(osc::Argument::s(v.toString()));
            else if (v.typeId() == QMetaType::Int) m.args.push_back(osc::Argument::i(v.toInt()));
            else m.args.push_back(osc::Argument::f(v.toFloat()));
        }
        m_osc->send(dest, m);
    };
    for (const auto &x : sends) {
        if (x.delayMs <= 0) sendOne(x);
        else QTimer::singleShot(x.delayMs, this, [sendOne, x] { sendOne(x); });
    }
    emit statusMessage(tr("Trigger → %1 (%2)").arg(a.summary(), desk.summary()));
    return true;
}

bool GoEngine::sendTriggerAction(const audio::TriggerAction &a, const cues::Cue *context)
{
    using Kind = audio::TriggerAction::Kind;
    auto status = [&](const QString &m) { emit statusMessage(m); };
    switch (a.kind) {
    case Kind::None:
        return false;
    case Kind::Osc: {
        if (!m_osc || a.address.isEmpty()) return false;
        osc::Message m;
        m.address = a.address;
        m.args = osc::parseArgs(a.args);
        // No address of its own = the lighting desk set in Preferences.
        const auto desk = core::LightingDesk::load();
        const QString host = a.host.isEmpty() ? desk.host : a.host;
        const int     port = a.port > 0 ? a.port : desk.port;
        const osc::Destination dest{QStringLiteral("light-trigger"), tr("Lighting trigger"),
                                    host, quint16(port),
                                    static_cast<osc::Destination::Transport>(a.transport)};
        const bool ok = m_osc->send(dest, m);
        status(ok ? tr("Trigger → %1").arg(a.summary())
                  : tr("Trigger: OSC send to %1:%2 failed").arg(host).arg(port));
        return ok;
    }
    case Kind::Desk:
        return sendDeskAction(a);
    case Kind::Midi: {
        if (!m_midi) return false;
        const QByteArray bytes = a.midiBytes();
        if (bytes.isEmpty()) { status(tr("Trigger: bad MIDI bytes")); return false; }
        const bool ok = m_midi->sendRaw(a.midiPort, bytes);
        status(ok ? tr("Trigger → %1").arg(a.summary())
                  : tr("Trigger: MIDI %1").arg(m_midi->lastError()));
        return ok;
    }
    case Kind::Msc: {
        if (!m_midi) return false;
        const bool ok = m_midi->sendMsc(a.midiPort, quint8(a.deviceId), quint8(a.commandFormat),
                                        quint8(a.command), a.mscPayload());
        status(ok ? tr("Trigger → %1").arg(a.summary())
                  : tr("Trigger: MSC %1").arg(m_midi->lastError()));
        return ok;
    }
    case Kind::FireCue: {
        auto *target = findCue(a.cueId, context);
        if (!target) { status(tr("Trigger: cue to fire not found")); return false; }
        // A trigger firing its own song would restart it, which fires the
        // trigger again, and again.
        const auto *ownSound = video::VideoCue::audioOf(const_cast<cues::Cue *>(context));
        if (target == context || (ownSound && target == ownSound)) {
            status(tr("Trigger: a song's trigger can't fire the song itself"));
            return false;
        }
        fire(target);
        return true;
    }
    }
    return false;
}

} // namespace quewi
