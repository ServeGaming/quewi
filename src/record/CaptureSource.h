#pragma once

// Where the recorder's audio comes from. The real one is a QAudioSource on
// its own QThread; tests swap in FakeCaptureSource through testing::hooks().
// Not used by the window.

#include "record/ShowRecorder.h"

#include <QByteArray>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace quewi::record {

class CaptureSource {
public:
    // Interleaved float frames, `channels` per frame, on the source's thread.
    using Sink = std::function<void(const float *interleaved, qint64 frames, int channels)>;

    virtual ~CaptureSource() = default;
    // Opens `deviceId` (empty = default) with at least `channels` channels.
    virtual bool start(const QByteArray &deviceId, int sampleRate, int channels, Sink sink, QString *error) = 0;
    virtual void stop() = 0;
    // Set when the device stops by itself (unplugged …); "" = fine. Any thread.
    virtual QString runtimeError() const = 0;
};

std::unique_ptr<CaptureSource> makeQtCaptureSource();

// Generated audio on a thread of its own — for tests.
class FakeCaptureSource : public CaptureSource {
public:
    // Fill `frames` interleaved frames starting at `startFrame`.
    using Generator = std::function<void(float *out, qint64 startFrame, qint64 frames, int channels)>;

    FakeCaptureSource(int channels, Generator gen, int blockFrames = 480, bool realTime = true);
    ~FakeCaptureSource() override;
    bool start(const QByteArray &deviceId, int sampleRate, int channels, Sink sink, QString *error) override;
    void stop() override;
    QString runtimeError() const override;

    // Stop delivering for this long once (a device gap). Any thread.
    void stallOnce(int ms) { m_stallMs.store(ms); }
    void failNow(const QString &why);

private:
    int m_channels;
    Generator m_gen;
    int m_block;
    bool m_realTime;
    std::thread m_thread;
    std::atomic<bool> m_run{ false };
    std::atomic<int> m_stallMs{ 0 };
    mutable std::mutex m_errMutex;
    QString m_error;
};

namespace testing {
// Test seams for the engine. Defaults = real behaviour.
struct Hooks {
    // Non-null: the engine records from this instead of a real device.
    std::function<std::unique_ptr<CaptureSource>()> sourceFactory;
    bool useDevices = false;            // inputDevices() returns `devices`
    QVector<InputDevice> devices;
    std::function<qint64(const QString &)> freeBytes;   // disk space override
    qint64 ringFrames = 0;              // ring size in frames; 0 = default (~8 s)
    qint64 rf64Threshold = 0;           // 0 = default
    QString settingsFile;               // non-empty: an ini file instead of QSettings("ServeGaming","quewi")
    int tcGraceMs = 1500;               // how long LTC/MTC may take to show up
    int sizePatchMs = 2000;             // header size patch interval

    // RecordingSession playback without an audio device (CI): play() opens no
    // QAudioSink; while playing, playbackPull is set by the session and pulls
    // the next `frames` stereo frames (interleaved L/R) exactly as the device
    // would. Returns the frames written (the rest is silence).
    bool playbackWithoutDevice = false;
    std::function<qint64(float *stereo, qint64 frames)> playbackPull;
    // RecordingSession: where the stem cache (audio extracted for the editor,
    // peak caches that can't go next to the take) lives; "" = QStandardPaths.
    QString sessionCacheDir;
};
Hooks &hooks();
void resetHooks();
// The writer sleeps this long after each block (ms) — read every block, so a
// test can make the drive "fall behind" for a while.
std::atomic<int> &writerStallMs();
} // namespace testing

} // namespace quewi::record
