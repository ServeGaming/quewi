#pragma once

#include "audio/SampleStore.h"

#include <QObject>
#include <QString>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class QAudioDecoder;

namespace quewi::audio {

namespace wav { struct Layout; }

// Immutable snapshot of a decoded PCM buffer + its metadata. Published
// atomically via AudioFile::snapshot() so the audio mixer can hold a
// shared_ptr<const Snapshot> for the lifetime of a voice without any
// risk of the GUI thread pulling the samples out from under the
// real-time callback (e.g. clear / reverseSamples / re-load).
struct AudioBufferSnapshot {
    // Shared, immutable backing buffer. Holding a shared_ptr keeps the
    // bytes alive for the voice's lifetime even if AudioFile cow-swaps
    // its m_samples to a bigger backing on capacity overflow. Lets
    // publishSnapshot() copy a pointer instead of megabytes of audio,
    // which was the cause of the heap churn that looked like a leak
    // when the GO button was spammed mid-decode.
    // (A SampleStore: heap memory for short files, a memory-mapped cache
    // file for long ones - see SampleStore.h.)
    std::shared_ptr<const SampleStore> samples;
    int    channelCount = 0;
    int    sampleRate   = 0;
    qint64 frameCount   = 0;
};

// Decoded PCM held in float32, interleaved by channel. Loading is
// asynchronous: kick it off with `load(path)`, listen for `stateChanged`
// or query `state()`. The decoded buffer and the peak overview are
// safe to read once state == Loaded.
//
// Uncompressed WAV (RIFF/RF64/BWF, PCM or float — see WavReader.h) is read
// by quewi itself on a worker thread; everything else goes to QAudioDecoder.
// A WAV whose header makes no sense fails here and is never handed to the
// decoder (Qt's FFmpeg plugin can crash on those).
//
// Peak overview: one peak (max-abs amplitude) per `kPeakBlock` source
// samples per channel. Used by the waveform widget — cheap to render
// even for hour-long files.
class AudioFile : public QObject {
    Q_OBJECT
public:
    static constexpr int kPeakBlock = 256;

    enum class State {
        Empty,
        Loading,
        Loaded,
        Failed,
    };
    Q_ENUM(State)

    explicit AudioFile(QObject *parent = nullptr);
    ~AudioFile() override;

    void load(const QString &path);
    void clear();
    // Adopt already-decoded interleaved PCM and become Loaded immediately,
    // with no decoder. Used by the mixer tests to feed exact, synthetic
    // signals; also handy for generated audio.
    void loadFromSamples(std::vector<float> interleaved, int channels, int sampleRate);

    State    state()       const { return m_state; }
    QString  path()        const { return m_path; }
    QString  errorString() const { return m_error; }

    // Valid once state == Loaded:
    int   sampleRate()   const { return m_sampleRate; }
    int   channelCount() const { return m_channelCount; }
    qint64 frameCount() const  { return m_frameCount; } // frames = samples per channel
    double durationSeconds() const;

    // Interleaved float32 buffer. Size == frameCount * channelCount.
    const SampleStore &samples() const { return *m_samples; }

    // Resident memory cost — what this file currently holds in RAM,
    // including the published snapshot (which holds a copy until the
    // mixer drops it). Used by the global memory-budget tracker.
    qint64 bytesUsed() const;

    // Peaks: one float per peak block per channel, interleaved.
    // Size == ceil(frameCount / kPeakBlock) * channelCount.
    const std::vector<float> &peaks() const { return m_peaks; }

    // Real-time-safe snapshot of the decoded buffer + metadata. Returns
    // the most recently published immutable snapshot, or null if no
    // buffer has been published yet (state != Loaded). The audio mixer
    // calls this once at fire() time and holds the shared_ptr for the
    // voice's lifetime, so concurrent edits or re-loads on the GUI
    // thread can't invalidate the in-flight playback.
    std::shared_ptr<const AudioBufferSnapshot> snapshot() const;

    // In-memory edits — non-destructive against the original file (a
    // re-load via load(path) restores the source). Phase 9's full audio
    // editor adds undo, multi-track, and effects on top of these.
    void reverseSamples();
    void normaliseSamples(float targetPeak = 0.891f); // -1 dBFS

    // True when the last load() went through quewi's own WAV reader.
    bool decodedNatively() const { return m_native; }
    // Test seam: how many times any AudioFile has started a QAudioDecoder.
    static int qtDecoderStarts();

signals:
    void stateChanged(State s);

private slots:
    void onBufferReady();
    void onFinished();
    void onError();

private:
    struct NativeJob;

    void setState(State s);
    void startQtDecoder();
    // quewi's WAV reader: the worker thread, and its results back on our thread.
    void startNative();
    void stopNative();
    static void runNative(AudioFile *self, std::shared_ptr<NativeJob> job, quint64 gen,
                          QString path);
    void onNativeHeader(quint64 gen, const wav::Layout &l);
    void onNativeChunk(quint64 gen, const std::vector<float> &interleaved, qint64 frames);
    void onNativeDone(quint64 gen, const QString &error);
    // Shared by both decoders.
    bool reserveFor(size_t samples);
    float *appendSpace(size_t samples);
    void publishProgress();
    void finishDecode();
    void failDecode(const QString &error);
    void buildPeaksIncrementally(qint64 newFramesEnd);
    void publishSnapshot();
    void clearSnapshot();
    void releaseDecodedPages();
    void retireDecoder();
    std::shared_ptr<SampleStore> copyOfSamples() const;

    // Mutex-guarded shared_ptr. We'd rather have std::atomic<shared_ptr>
    // (C++20, P0718) but libc++ on macOS hasn't implemented it as of
    // Xcode 15 / Qt 6.8 — its primary std::atomic<T> demands T be
    // trivially copyable, which shared_ptr isn't. Mutex is portable
    // and effectively as fast: the audio thread takes an uncontended
    // mutex once per buffer (~10 ms) and the GUI thread takes it
    // every ~2 s during decode for the publish swap. Uncontended on
    // every modern platform is a single CAS, comparable to an atomic
    // load.
    mutable std::mutex                          m_publishMutex;
    std::shared_ptr<const AudioBufferSnapshot>  m_published;

    State                          m_state = State::Empty;
    QString                        m_path;
    QString                        m_error;

    std::unique_ptr<QAudioDecoder> m_decoder;
    std::shared_ptr<NativeJob>     m_job;
    std::thread                    m_worker;
    quint64                        m_loadGen = 0;   // results from an older load are dropped
    bool                           m_native = false;
    int                            m_sampleRate = 0;
    int                            m_channelCount = 0;
    qint64                         m_frameCount = 0;

    // Shared, mutable-only-on-GUI-thread backing. The audio thread reads
    // through immutable snapshots that share this pointer, so capacity
    // overflows during decode COW into a fresh backing rather than
    // realloc'ing under live readers.
    std::shared_ptr<SampleStore>   m_samples;
    // Disk stores: decoded samples up to here have been dropped from the
    // working set (only the newly decoded stretch is released each time).
    size_t                         m_releasedSamples = 0;
    std::vector<float>             m_peaks;
    qint64                         m_peakFramesProcessed = 0;
    // Progressive publication cursor. publishSnapshot() runs every
    // ~2 seconds of decoded audio so cues fired mid-decode have a
    // valid (partial) snapshot to play.
    qint64                         m_lastPublishedFrames = 0;
};

} // namespace quewi::audio
