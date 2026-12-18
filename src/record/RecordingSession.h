#pragma once

// Show Recorder phase 2 — open a recording, work with its stems (docs/dev/show-recorder.md,
// "Phase 2"). THE CONTRACT between the engine (src/record/RecordingSession.cpp) and the
// window (src/ui/RecordingWindow.*). Change it only together.
//
// A take is ONE Broadcast WAV holding every stem (one channel each) plus its .quewirec
// sidecar. Opening it never modifies the WAV: everything done here (names, gain, pan, mute,
// solo, colours, trims, fades, effects, cut-outs) is a non-destructive "mix" kept in the
// .quewirec under "mix", and only applied when playing or exporting.
//
// Takes are long (3 h × 32 stems × 48 kHz = 66 GB as float) so nothing is decoded whole:
// playback streams from the WAV, waveforms come from a peak cache (".quewirec.peaks",
// rebuilt if missing or stale), and a stem is only extracted to its own audio file when
// it's opened in the audio editor or exported.

#include "record/RecordingMeta.h"

#include <QColor>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

class QUndoStack;
namespace quewi::audio { class AudioEditorModel; }

namespace quewi::record {

// One stem: a channel of the take, with its non-destructive settings.
struct StemMix {
    int     channel = 0;           // 0-based channel in the WAV
    QString name;                  // starts as the recorded channel name
    QColor  color;                 // invalid = automatic
    double  gainDb = 0.0;          // -inf..+12 (≤ -96 treated as off)
    double  pan = 0.0;             // -1 .. +1 for the stereo mixdown
    bool    mute = false;
    bool    solo = false;
    bool    hidden = false;        // folded away in the window, still exported if chosen
    // Edits from the audio editor: {"version":1,"from":F,"to":T,"model":<AudioEditorModel
    // JSON>}; the editor's timeline 0 is take sample F and its render replaces [F, T).
    // Empty = untouched. Applied on playback and export.
    QJsonObject edits;
    bool edited() const { return !edits.isEmpty(); }
};

// What to export.
struct ExportRequest {
    enum class Kind {
        Stems,          // each chosen stem to its own mono BWF
        Mixdown,        // one stereo BWF of the mix (gain/pan/mute/solo/edits)
        Multitrack,     // one poly BWF of the chosen stems (edits applied), like the take
    };
    Kind kind = Kind::Stems;
    QVector<int> stems;            // indexes into stems(); empty = all not-hidden stems
    qint64 fromSample = 0;         // range in take samples; to < 0 = to the end
    qint64 toSample = -1;
    QString folder;                // Stems: files go here, named "<take> - <nn> <stem>.wav"
    QString path;                  // Mixdown / Multitrack: the file
    bool applyEdits = true;        // false = raw channels (Stems / Multitrack only)
    bool float32 = false;          // false = 24-bit PCM
    // Every exported file keeps: timecode (bext TimeReference shifted by fromSample),
    // bext/iXML (stem name as track name), INFO, and the take's markers inside the range.
};

class RecordingSession : public QObject {
    Q_OBJECT
public:
    // Every call is virtual so a test can stand in for the engine (the Recording
    // window's tests use a made-up take: tests/FakeRecordingSession.*).
    explicit RecordingSession(QObject *parent = nullptr);
    ~RecordingSession() override;

    // Open a take: the .quewirec, or the .wav next to one. A .wav with no sidecar
    // (or another app's poly WAV) opens too: stems named from iXML, else "Ch n".
    virtual bool open(const QString &path, QString *error = nullptr);
    virtual void close();
    virtual bool isOpen() const;
    // The take was written by quewi 1.4.0 with a malformed fmt chunk (other apps
    // may refuse it). Never repaired on open — see record::repairFmtChunk.
    virtual bool needsFmtRepair() const;
    virtual QString wavPath() const;
    virtual QString sidecarPath() const;           // may not exist yet for a bare .wav
    virtual const TakeMeta &meta() const;          // markers, timecode, info, dropouts…
    virtual int sampleRate() const;
    virtual qint64 frames() const;
    virtual double seconds() const;
    virtual QString timecodeAt(qint64 sample) const;   // "hh:mm:ss:ff" in the take's rate

    // ── Stems ───────────────────────────────────────────────────────────
    virtual int stemCount() const;
    virtual const StemMix &stem(int i) const;
    virtual void setStem(int i, const StemMix &s);     // undoable via undoStack()
    // Waveform: min/max pairs for [from, to) samples into `buckets` buckets.
    // Cheap (peak cache); returns false while the cache is still building.
    virtual bool peaks(int stem, qint64 from, qint64 to, int buckets, QVector<float> *minMax) const;
    virtual double peakCacheProgress() const;          // 0..1; 1 = ready

    // ── Mix, saved in the .quewirec ("mix"): ─────────────────────────────
    virtual bool isDirty() const;
    virtual bool save(QString *error = nullptr);       // writes only the sidecar; never the WAV
    virtual QUndoStack *undoStack() const;

    // ── Playback (streams from disk through quewi's audio output) ───────
    virtual void play(qint64 fromSample);
    virtual void stop();
    virtual bool isPlaying() const;
    virtual qint64 playhead() const;
    virtual void setLoop(qint64 from, qint64 to);      // to < 0 = no loop
    virtual void setOutputDevice(const QByteArray &deviceId);   // empty = quewi's main output
    // Live level per stem while playing (0..1 peak since last call).
    virtual QVector<float> takeLevels();

    // ── The audio editor ────────────────────────────────────────────────
    // An AudioEditorModel for one stem over [from, to) (whole take if to < 0), with
    // the stem's existing edits applied. The stem's audio is extracted to a cached
    // mono file first (async: `ready` is called on the GUI thread; `progress` 0..1).
    // When the editor closes, commitStemEdits() stores its JSON into the stem.
    virtual void openStemInEditor(int stem, qint64 from, qint64 to,
                          std::function<void(std::shared_ptr<audio::AudioEditorModel>)> ready,
                          std::function<void(double)> progress = {});
    virtual void commitStemEdits(int stem, const audio::AudioEditorModel &model);
    virtual void clearStemEdits(int stem);

    // ── Export (on a worker thread) ─────────────────────────────────────
    virtual QString whyNotExport(const ExportRequest &r) const;   // empty = OK
    virtual void startExport(const ExportRequest &r);
    virtual void cancelExport();
    virtual bool isExporting() const;

    // A selection, mixed, as a new audio file for an audio cue (e.g. "make a cue from
    // the band's version of this song"). Same as a Mixdown export of the range.
    virtual void startMakeCueFile(qint64 from, qint64 to, const QString &path);

signals:
    void stemsChanged();                       // a stem's settings / edits changed
    void peakCacheChanged(double progress);
    void playheadMoved(qint64 sample);         // ~30 Hz while playing
    void playingChanged(bool playing);
    void dirtyChanged(bool dirty);
    void exportProgress(double progress, const QString &what);
    void exportFinished(bool ok, const QString &message, const QStringList &files);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Record-time option (RecorderSettings::alsoPerChannelFiles): besides the poly take, write
// each channel to "<take> - <nn> <name>.wav" (mono BWF, same timecode/markers). Implemented
// in ShowRecorder; listed here so the window and docs say the same thing.

} // namespace quewi::record
