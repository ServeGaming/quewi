#pragma once

// The Show Recorder engine — see docs/dev/show-recorder.md.
//
// THIS HEADER IS THE CONTRACT between the engine (src/record/, quewi_record)
// and its window (src/ui/RecorderWindow). Change it only by agreement.
//
// Threading: every public method and every signal is GUI-thread. Audio is
// captured on an internal thread and written by another; the GUI never
// touches samples.

#include "record/Timecode.h"

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

namespace quewi::record {

// One input device as the recorder sees it.
struct InputDevice {
    QByteArray id;              // QAudioDevice::id()
    QString    name;            // "Yamaha DM7", "SQ", "Dante Virtual Soundcard"
    int        maxChannels = 0;
    QVector<int> sampleRates;   // supported, e.g. {44100, 48000, 96000}
    int        preferredRate = 48000;
    bool       isDefault = false;
};

enum class SampleFormat { Pcm24, Float32 };

enum class TimecodeSource { TimeOfDay, FreeRun, Ltc, Mtc };

// Free-text metadata, all optional. Lands in bext / iXML / LIST-INFO /
// sidecars (see the design doc for where each goes).
struct RecordingInfo {
    QString show;           // iXML PROJECT, INFO IPRD
    QString venue;          // iXML LOCATION_NAME
    QString performance;    // "Fri eve, perf 12" — iXML SCENE
    QString engineer;       // INFO IART, iXML USER
    QString console;        // "Yamaha DM7" (prefilled from the Mix link)
    QString notes;          // iXML NOTE, INFO ICMT
};

struct RecorderSettings {
    QByteArray deviceId;            // empty = system default input
    int        sampleRate = 48000;
    // Which device channels to record, 1-based, in file order. Empty = all.
    QVector<int> channels;
    QStringList  channelNames;      // parallel to the recorded channels; "" = "Ch n"
    SampleFormat format = SampleFormat::Pcm24;

    QString folder;                 // must exist and be writable

    TimecodeSource tcSource = TimecodeSource::TimeOfDay;
    Timecode::Rate tcRate = Timecode::Rate::Fps30;
    QString        freeRunStart = QStringLiteral("01:00:00:00");
    int            ltcChannel = 0;  // 1-based device channel carrying LTC (Ltc source)
    QString        mtcPort;         // MIDI input port name (Mtc source)

    RecordingInfo info;

    // Besides the one file with every stem, also write each channel to its own
    // mono BWF ("<take> - <nn> <name>.wav", same timecode and markers).
    bool alsoPerChannelFiles = false;
};

// A marker in the take.
struct Marker {
    qint64  sample = 0;         // frame offset in the file
    double  seconds = 0.0;
    QString timecode;           // "19:32:04:12" (";" before frames when drop-frame)
    QString kind;               // "go", "manual", "panic", "fadeAll", "stop", "tc", "dropout", "note"
    QString name;               // what the marker list shows: "Q 23 · Defying Gravity"
    QString cueNumber;          // "23"   (go markers)
    QString cueName;
    QString cueList;
    QString who;                // the computer that fired it (collab), "" = this one
};

class ShowRecorder : public QObject {
    Q_OBJECT
public:
    enum class State { Idle, Arming, Recording, Stopping, Failed };
    Q_ENUM(State)

    explicit ShowRecorder(QObject *parent = nullptr);
    ~ShowRecorder() override;

    // ── Devices ────────────────────────────────────────────────────────
    static QVector<InputDevice> inputDevices();

    // ── Before recording ───────────────────────────────────────────────
    // Why it can't record with these settings ("" = it can): missing /
    // unwritable folder, no device, no channels, not enough disk, …
    QString whyNot(const RecorderSettings &s) const;
    // Bytes one second of audio takes with these settings.
    static qint64 bytesPerSecond(const RecorderSettings &s);
    // Free bytes on the folder's drive, and how long that records for (s).
    static qint64 freeBytes(const QString &folder);
    static double secondsLeft(const RecorderSettings &s);
    // The file the next take would be written to (take number filled in).
    static QString nextFilePath(const RecorderSettings &s, const QDateTime &when = QDateTime::currentDateTime());

    // Live input metering without recording (so channels can be checked
    // and named first). Peaks arrive through levels().
    bool startMonitoring(const RecorderSettings &s);
    void stopMonitoring();
    bool isMonitoring() const;

    // ── Recording ──────────────────────────────────────────────────────
    bool start(const RecorderSettings &s);   // false → lastError()
    void stop();                              // finalizes the file + sidecars
    State state() const { return m_state; }
    bool isRecording() const { return m_state == State::Recording; }
    QString lastError() const { return m_lastError; }

    QString filePath() const;                 // current / last take
    double  elapsedSeconds() const;
    qint64  bytesWritten() const;
    QString currentTimecode() const;          // live TC display; "" when idle
    int     dropouts() const;                 // count this take
    bool    timecodeLocked() const;           // LTC/MTC: is the source being received?

    // Per recorded channel, the peak (linear 0..1+) since the last call.
    QVector<float> levels();

    // ── Markers ────────────────────────────────────────────────────────
    // Ignored unless recording. `m.sample` / seconds / timecode are filled
    // in by the recorder (the moment of the call).
    void addMarker(Marker m);
    void addMarker(const QString &kind, const QString &name);
    QVector<Marker> markers() const;

    // Settings remembered per computer (QSettings "record/…"): last device,
    // folder, format, TC, info, channel names per device.
    static RecorderSettings loadSettings();
    static void saveSettings(const RecorderSettings &s);
    static QString defaultFolder();          // ~/Music/quewi Recordings

    // An unfinished take left by a crash / pulled cable: repairs every one
    // found in `folder` (header sizes from the file length, sidecar marked
    // recovered). Returns the repaired paths.
    static QStringList recoverUnfinished(const QString &folder);

signals:
    void stateChanged(quewi::record::ShowRecorder::State state);
    void markerAdded(const quewi::record::Marker &m);
    void dropout(int totalThisTake);
    // Low disk: secondsLeft under 15 min (once per take), then the recorder
    // stops itself at 1 GB free and emits stopped with the reason.
    void diskLow(double secondsLeft);
    void stopped(const QString &filePath, const QString &reason);
    void errorOccurred(const QString &message);

private:
    class Impl;
    std::unique_ptr<Impl> d;
    State   m_state = State::Idle;
    QString m_lastError;
    friend class Impl;
};

} // namespace quewi::record
