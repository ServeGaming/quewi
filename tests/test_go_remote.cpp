#include <QTest>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtEndian>

#include "GoEngine.h"
#include "audio/AudioCue.h"
#include "audio/AudioEngine.h"
#include "core/CueList.h"
#include "core/Workspace.h"
#include "cues/MemoCue.h"

#include <memory>

using namespace quewi;

// GoEngine's shared-outputs hooks (docs/dev/collaboration.md, Part 2): the
// host's router sends a cue's action to another computer; a guest runs what it
// is sent in "remote action" mode; panic and friends are forwarded to the
// machines playing for the host. With no router set everything is as before
// (every other suite).
namespace {

QString writeWav(const QString &dir)
{
    const int rate = 48000, chans = 2, frames = rate / 4;
    QByteArray pcm(frames * chans * 2, '\0');
    auto le32 = [](quint32 v) { QByteArray b(4, '\0'); qToLittleEndian(v, b.data()); return b; };
    auto le16 = [](quint16 v) { QByteArray b(2, '\0'); qToLittleEndian(v, b.data()); return b; };
    QByteArray f = "RIFF" + le32(36 + pcm.size()) + "WAVEfmt " + le32(16) + le16(1) + le16(chans)
                 + le32(rate) + le32(rate * chans * 2) + le16(chans * 2) + le16(16)
                 + "data" + le32(pcm.size()) + pcm;
    const QString path = dir + QStringLiteral("/tone.wav");
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly)) return {};
    out.write(f);
    return path;
}

bool any(const QSignalSpy &spy, const QString &part)
{
    for (const auto &args : spy)
        if (args.value(0).toString().contains(part)) return true;
    return false;
}

bool startedOrFailed(const QSignalSpy &s)
{
    return any(s, QStringLiteral("▶")) || any(s, QStringLiteral("audio engine failed"));
}

struct Rig {
    core::Workspace ws;
    audio::AudioEngine audio;
    GoEngine go;
    audio::AudioCue *tone = nullptr;
    cues::MemoCue *memoA = nullptr, *memoB = nullptr;
    explicit Rig(const QString &wav)
    {
        auto *list = ws.addCueList(std::make_unique<core::CueList>(QStringLiteral("Main")));
        auto c = std::make_unique<audio::AudioCue>();
        c->setField(QStringLiteral("name"), QStringLiteral("Tone"));
        c->setField(QStringLiteral("filePath"), wav);
        tone = c.get();
        list->insertCue(0, std::move(c));
        auto a = std::make_unique<cues::MemoCue>();
        memoA = a.get();
        list->insertCue(1, std::move(a));
        auto b = std::make_unique<cues::MemoCue>();
        memoB = b.get();
        list->insertCue(2, std::move(b));
        go.setWorkspace(&ws);
        go.setAudioEngine(&audio);
    }
};

} // namespace

Q_DECLARE_METATYPE(quewi::cues::Cue *)

class GoRemoteTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { qRegisterMetaType<quewi::cues::Cue *>(); }

    void routedAwayPlaysNothingHere()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        const QUuid machine = QUuid::createUuid();
        QList<std::tuple<QUuid, QUuid, collab::RunPart>> runs;
        r.go.setRouter(
            [&](const cues::Cue *c) {
                return c == r.tone ? QList<collab::RouteDest>{ { machine, collab::RunPart::All } }
                                   : QList<collab::RouteDest>{};
            },
            [&](const QUuid &m, const cues::Cue *c, collab::RunPart p) {
                runs.append({ m, c->id(), p });
                return true;
            });
        QSignalSpy status(&r.go, &GoEngine::statusMessage);
        QSignalSpy fired(&r.go, &GoEngine::cueFired);

        r.go.fire(r.tone);
        QCOMPARE(runs.size(), 1);
        QCOMPARE(std::get<0>(runs[0]), machine);
        QCOMPARE(std::get<1>(runs[0]), r.tone->id());
        QCOMPARE(fired.count(), 1);                    // the host still counts it as fired
        QTest::qWait(300);
        QVERIFY(!startedOrFailed(status));             // and plays nothing itself
        QVERIFY(!any(status, QStringLiteral("loading")));
        QCOMPARE(r.tone->currentVoiceId(), quint64(0));

        // Logic (a memo) is not routed: it runs here as always.
        r.go.fire(r.memoA);
        QCOMPARE(runs.size(), 1);
        QCOMPARE(fired.count(), 2);
    }

    void anUnreachableMachinePlaysHere()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        r.go.setRouter(
            [&](const cues::Cue *) { return QList<collab::RouteDest>{ { QUuid::createUuid(), collab::RunPart::All } }; },
            [&](const QUuid &, const cues::Cue *, collab::RunPart) { return false; });
        QSignalSpy status(&r.go, &GoEngine::statusMessage);
        r.go.fire(r.tone);
        QTRY_VERIFY_WITH_TIMEOUT(startedOrFailed(status), 10000);
    }

    void aGuestRunsWhatItIsSent()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        // Even with a pre-wait and auto-continue on the cue, a remote action
        // runs just the action: the host owns the timing and the chain.
        r.tone->setField(QStringLiteral("preWait"), 5.0);
        r.tone->setField(QStringLiteral("continueMode"), int(cues::ContinueMode::AutoContinue));
        QSignalSpy status(&r.go, &GoEngine::statusMessage);
        QSignalSpy fired(&r.go, &GoEngine::cueFired);

        QVERIFY(r.go.fireRemoteAction(r.tone->id()));
        QTRY_VERIFY_WITH_TIMEOUT(startedOrFailed(status), 10000);   // no 5 s pre-wait
        QCOMPARE(fired.count(), 0);                                  // not "fired" on this copy
        QVERIFY(!r.go.isPaused());

        // Unknown cue: refused, nothing breaks.
        QVERIFY(!r.go.fireRemoteAction(QUuid::createUuid()));
        // A copy with no router never routes (a guest is never a host).
        QTest::qWait(300);
        QCOMPARE(fired.count(), 0);
    }

    void aGuestReportsPlayingAndTheNaturalEnd()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        QSignalSpy finished(&r.go, &GoEngine::remoteCueFinished);
        QVERIFY(r.go.fireRemoteAction(r.tone->id()));
        // Loading or playing, it is on the list until it ends.
        QVERIFY(r.go.remotePlayingIds().contains(r.tone->id()));
        // The voice ends by itself (a quarter second of silence). Without a sound
        // device the engine fails instead; then there's nothing to end.
        QSignalSpy status(&r.go, &GoEngine::statusMessage);
        QTRY_VERIFY_WITH_TIMEOUT(startedOrFailed(status), 10000);
        if (any(status, QStringLiteral("audio engine failed")))
            QSKIP("no sound device here: the natural end can't be observed");
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QCOMPARE(finished[0].at(0).toUuid(), r.tone->id());
        QTRY_VERIFY_WITH_TIMEOUT(r.go.remotePlayingIds().isEmpty(), 3000);
    }

    void aRemoteActionIsStoppedByPanic()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        QVERIFY(r.go.fireRemoteAction(r.tone->id()));
        QVERIFY(!r.go.remotePlayingIds().isEmpty());
        r.go.applyTransport(QStringLiteral("panic"), 0.0);
        QVERIFY(r.go.remotePlayingIds().isEmpty());
    }

    void theHostSaysAMachineFinishedACue()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        // Auto-follow: the next cue fires only when this one finishes.
        r.memoA->setField(QStringLiteral("continueMode"), int(cues::ContinueMode::AutoFollow));
        QSignalSpy fired(&r.go, &GoEngine::cueFired);
        QSignalSpy finished(&r.go, &GoEngine::cueFinished);
        r.go.fire(r.memoA);                     // instant: finishes by itself ...
        QTRY_VERIFY_WITH_TIMEOUT(fired.count() >= 2, 3000);   // ... and follows into memoB
        QCOMPARE(fired.at(1).at(0).value<cues::Cue *>(), static_cast<cues::Cue *>(r.memoB));

        // A routed cue on auto-follow waits for the machine's word.
        r.tone->setField(QStringLiteral("continueMode"), int(cues::ContinueMode::AutoFollow));
        r.go.setRouter([&](const cues::Cue *c) {
                           return c == r.tone ? QList<collab::RouteDest>{ { QUuid::createUuid(), collab::RunPart::All } }
                                              : QList<collab::RouteDest>{};
                       },
                       [](const QUuid &, const cues::Cue *, collab::RunPart) { return true; });
        fired.clear();
        r.go.fire(r.tone);
        QTest::qWait(400);
        QCOMPARE(fired.count(), 1);             // only the tone: nothing followed yet
        r.go.noteRemoteFinished(r.tone->id());
        QTRY_VERIFY_WITH_TIMEOUT(fired.count() >= 2, 3000);   // the next cue fired
        QCOMPARE(fired.at(1).at(0).value<cues::Cue *>(), static_cast<cues::Cue *>(r.memoA));
    }

    void panicAndFriendsAreForwardedOnlyFromTheHost()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        QList<QPair<QString, double>> sent;
        r.go.setTransportForwarder([&](const QString &what, double s) { sent.append({ what, s }); });
        r.go.cancelAll(0.05);
        r.go.fadeAll(2.0);
        r.go.pauseAll();
        r.go.resumeAll();
        QCOMPARE(sent.size(), 4);
        QCOMPARE(sent[0].first, QStringLiteral("panic"));
        QCOMPARE(sent[1], qMakePair(QStringLiteral("fadeAll"), 2.0));
        QCOMPARE(sent[2].first, QStringLiteral("pause"));
        QCOMPARE(sent[3].first, QStringLiteral("resume"));
        // Ordered BY the host: obeyed here, not passed on.
        sent.clear();
        r.go.applyTransport(QStringLiteral("panic"), 0.05);
        r.go.applyTransport(QStringLiteral("fadeAll"), 1.0);
        r.go.applyTransport(QStringLiteral("pause"), 0.0);
        QVERIFY(r.go.isPaused());
        r.go.applyTransport(QStringLiteral("resume"), 0.0);
        QVERIFY(!r.go.isPaused());
        QVERIFY(sent.isEmpty());
    }

    // ── Fade & Pause ────────────────────────────────────────────────
    // A pending pre-wait stands in for "something to freeze" (the level ramps
    // themselves are driven in tests/e2e/fade_pause.py with a real voice).
    void fadePauseFadesThenPausesAndFadeInResumes()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        r.memoA->setField(QStringLiteral("preWait"), 30.0);
        r.go.fire(r.memoA);
        QSignalSpy state(&r.go, &GoEngine::fadePauseChanged);

        r.go.fadeOutAndPause(0.2);
        QVERIFY(r.go.isFadePaused());             // the UI can switch at once…
        QVERIFY(r.go.isFadingOut());
        QVERIFY(!r.go.isPaused());                // …but the pause waits for the ramp
        QCOMPARE(state.count(), 1);
        QCOMPARE(state.last().at(0).toBool(), true);
        QTRY_VERIFY_WITH_TIMEOUT(r.go.isPaused(), 3000);
        QVERIFY(r.go.isFadePaused());
        QVERIFY(!r.go.isFadingOut());

        r.go.fadeInAndResume(0.2);
        QVERIFY(!r.go.isFadePaused());
        QVERIFY(!r.go.isPaused());
        QCOMPARE(state.count(), 2);
        QCOMPARE(state.last().at(0).toBool(), false);
        r.go.cancelAll(0.05);
    }

    void fadeInWhileFadingOutCancelsThePause()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        r.memoA->setField(QStringLiteral("preWait"), 30.0);
        r.go.fire(r.memoA);
        r.go.fadeOutAndPause(0.6);
        QTest::qWait(150);
        r.go.fadeInAndResume(0.2);
        QVERIFY(!r.go.isFadePaused());
        QTest::qWait(900);                         // well past when the pause would have hit
        QVERIFY(!r.go.isPaused());
        QVERIFY(!r.go.isFadePaused());
        r.go.cancelAll(0.05);
    }

    void aPlainResumeWhileFadePausedFadesBackIn()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        r.memoA->setField(QStringLiteral("preWait"), 30.0);
        r.go.fire(r.memoA);
        r.go.setFadePauseSeconds(0.2);
        r.go.fadeOutAndPause(0.2);
        QTRY_VERIFY_WITH_TIMEOUT(r.go.isPaused(), 3000);
        r.go.resumeAll();                          // the Pause button's Resume
        QVERIFY(!r.go.isPaused());
        QVERIFY(!r.go.isFadePaused());
        r.go.cancelAll(0.05);
    }

    void panicAndFadeAllClearTheFadePause()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        for (int how = 0; how < 2; ++how) {
            r.memoA->setField(QStringLiteral("preWait"), 30.0);
            r.go.fire(r.memoA);
            QSignalSpy state(&r.go, &GoEngine::fadePauseChanged);
            r.go.fadeOutAndPause(0.2);
            QTRY_VERIFY_WITH_TIMEOUT(r.go.isPaused(), 3000);
            if (how == 0) r.go.cancelAll(0.05); else r.go.fadeAll(0.1);
            QVERIFY(!r.go.isFadePaused());
            QVERIFY(!r.go.isPaused());
            QCOMPARE(state.last().at(0).toBool(), false);
        }
    }

    void nothingLeftToPauseClearsTheState()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        r.go.fadeOutAndPause(0.1);                 // nothing plays, nothing waits
        QVERIFY(r.go.isFadePaused());
        QTRY_VERIFY_WITH_TIMEOUT(!r.go.isFadePaused(), 3000);
        QVERIFY(!r.go.isPaused());
    }

    void fadePauseIsForwardedToGuestsAsItsOwnTransport()
    {
        QTemporaryDir dir;
        Rig r(writeWav(dir.path()));
        r.memoA->setField(QStringLiteral("preWait"), 30.0);
        r.go.fire(r.memoA);
        QList<QPair<QString, double>> sent;
        r.go.setTransportForwarder([&](const QString &what, double s) { sent.append({ what, s }); });
        r.go.fadeOutAndPause(0.25);
        QTRY_VERIFY_WITH_TIMEOUT(r.go.isPaused(), 3000);
        r.go.fadeInAndResume(0.3);
        QCOMPARE(sent.size(), 2);                  // no stray "pause" / "resume"
        QCOMPARE(sent[0], qMakePair(QStringLiteral("fadePause"), 0.25));
        QCOMPARE(sent[1], qMakePair(QStringLiteral("fadeResume"), 0.3));
        // Ordered by the host: obeyed, not passed on.
        sent.clear();
        r.go.applyTransport(QStringLiteral("fadePause"), 0.2);
        QVERIFY(r.go.isFadePaused());
        QTRY_VERIFY_WITH_TIMEOUT(r.go.isPaused(), 3000);
        r.go.applyTransport(QStringLiteral("fadeResume"), 0.2);
        QVERIFY(!r.go.isFadePaused() && !r.go.isPaused());
        QVERIFY(sent.isEmpty());
        r.go.cancelAll(0.05);
    }
};

QTEST_MAIN(GoRemoteTests)
#include "test_go_remote.moc"
