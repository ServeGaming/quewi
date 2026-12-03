// Object audio is parked (core/Features.h). Parking it turns the engine path
// off, but the saved settings must survive untouched: a cue with object audio
// on has to write every object-audio field and read them all back, so that
// switching the feature on again brings the show's settings with it.
#include "audio/AudioCue.h"
#include "audio/AudioTrajectory.h"

#include <QtTest/QtTest>
#include <QJsonObject>
#include <QUuid>

using quewi::audio::AudioCue;
using quewi::audio::AudioTrajectory;

class TestObjectAudioParked : public QObject {
    Q_OBJECT
private slots:

    void objectFieldsSurviveRoundTrip() {
        const QUuid patch = QUuid::createUuid();

        AudioCue a;
        a.setField(QStringLiteral("objectAudio"),     true);
        a.setField(QStringLiteral("speakerPatchId"),  patch);
        a.setField(QStringLiteral("objAzimuth"),      30.0);
        a.setField(QStringLiteral("objElevation"),    10.0);
        a.setField(QStringLiteral("objSpread"),       0.25);
        AudioTrajectory t;
        t.addKeyframe({0.0,  0.0, 0.0, 0.0});
        t.addKeyframe({2.0, 90.0, 0.0, 0.5});
        a.setTrajectory(t);

        const QJsonObject payload = a.toPayload();
        QVERIFY(payload.value(QStringLiteral("objectAudio")).toBool());
        QCOMPARE(payload.value(QStringLiteral("speakerPatchId")).toString(),
                 patch.toString(QUuid::WithoutBraces));
        QCOMPARE(payload.value(QStringLiteral("objAzimuth")).toDouble(), 30.0);
        QCOMPARE(payload.value(QStringLiteral("objElevation")).toDouble(), 10.0);
        QCOMPARE(payload.value(QStringLiteral("objSpread")).toDouble(), 0.25);
        QVERIFY(payload.contains(QStringLiteral("trajectory")));

        AudioCue b;
        b.fromPayload(payload);
        QVERIFY(b.objectAudioEnabled());
        QCOMPARE(b.speakerPatchId(), patch);
        QCOMPARE(b.objectAzimuthDeg(), 30.0);
        QCOMPARE(b.objectElevationDeg(), 10.0);
        QCOMPARE(b.objectSpread(), 0.25);
        QCOMPARE(b.trajectory().keyframeCount(), 2);

        // Saving again writes the same object-audio payload.
        QCOMPARE(b.toPayload(), payload);
    }

    void objectOffWritesNoObjectFields() {
        AudioCue a;   // objectAudio defaults to off
        const QJsonObject payload = a.toPayload();
        QVERIFY(!payload.contains(QStringLiteral("objectAudio")));
        QVERIFY(!payload.contains(QStringLiteral("trajectory")));
    }
};

QTEST_APPLESS_MAIN(TestObjectAudioParked)
#include "test_object_audio_parked.moc"
