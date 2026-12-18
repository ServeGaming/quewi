#include "record/ShowRecorder.h"

#include "record/BwfFile.h"
#include "record/CaptureSource.h"
#include "record/Ltc.h"
#include "record/Mtc.h"
#include "record/RecordingMeta.h"
#include "record/SpscRing.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocale>
#include <QLockFile>
#include <QMediaDevices>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTemporaryFile>
#include <QTimer>
#if defined(Q_OS_MACOS)
#  if QT_CONFIG(permissions)
#    include <QPermissions>
#  endif
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>

namespace quewi::record {

namespace {

constexpr qint64 kReserveBytes = 1024LL * 1024 * 1024;   // stop at 1 GB free
constexpr double kWarnSeconds = 15.0 * 60.0;
constexpr int    kIxmlReserve = 64 * 1024;
constexpr int    kMaxChannels = 128;

QString appVersion()
{
    const QString v = QCoreApplication::applicationVersion();
    return v.isEmpty() ? QStringLiteral("dev") : v;
}

std::unique_ptr<QSettings> openSettings()
{
    const QString file = testing::hooks().settingsFile;
    if (!file.isEmpty()) return std::make_unique<QSettings>(file, QSettings::IniFormat);
    return std::make_unique<QSettings>(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
}

QString deviceKey(const QByteArray &id)
{
    return id.isEmpty() ? QStringLiteral("default") : QString::fromLatin1(id.toHex());
}

// File-name safe on every OS.
QString cleanName(const QString &s)
{
    QString out;
    out.reserve(s.size());
    for (QChar c : s) {
        if (c.unicode() < 0x20 || QStringLiteral("<>:\"/\\|?*").contains(c)) out += QLatin1Char('-');
        else out += c;
    }
    out = out.simplified();
    while (out.endsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char(' '))) out.chop(1);
    return out;
}

bool resolveDevice(const QByteArray &id, InputDevice *out)
{
    const auto list = ShowRecorder::inputDevices();
    if (list.isEmpty()) return false;
    if (id.isEmpty()) {
        for (const auto &d : list)
            if (d.isDefault) { *out = d; return true; }
        *out = list.first();
        return true;
    }
    for (const auto &d : list)
        if (d.id == id) { *out = d; return true; }
    return false;
}

QVector<int> resolvedChannels(const RecorderSettings &s, const InputDevice &dev)
{
    if (!s.channels.isEmpty()) return s.channels;
    QVector<int> all;
    for (int c = 1; c <= qMin(dev.maxChannels, kMaxChannels); ++c) all << c;
    return all;
}

void atomicMax(std::atomic<float> &a, float v)
{
    float cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}

QString todTimecode(Timecode::Rate r)
{
    const double secs = QTime::currentTime().msecsSinceStartOfDay() / 1000.0;
    return Timecode::format(Timecode::framesFromSeconds(secs, r), r);
}

enum class Perm { Go, Waiting, Denied };

} // namespace

// ═════════════════════════════════════════════════════════════════════════

class ShowRecorder::Impl {
public:
    explicit Impl(ShowRecorder *owner) : q(owner)
    {
        timer.setInterval(100);
        QObject::connect(&timer, &QTimer::timeout, q, [this] { tick(); });
    }

    ShowRecorder *q;

    // ── Capture (configured by the GUI while the source is stopped) ──────
    std::unique_ptr<CaptureSource> source;
    int sampleRate = 48000;
    std::vector<int> pick;               // 0-based device channel per recorded channel
    int ltcIndex = -1;
    std::vector<float> scratch, localPeak;
    std::vector<LtcFrame> ltcOut;
    std::unique_ptr<std::atomic<float>[]> peaks;
    int peakCount = 0;
    LtcDecoder ltc;
    std::atomic<qint64> devFrames{ 0 };
    std::atomic<qint64> captureStartNs{ 0 };
    std::atomic<qint64> lastBlockNs{ 0 };

    // LTC: capture thread → GUI
    mutable std::mutex ltcMutex;
    bool haveLtc = false;
    LtcFrame lastLtc;
    qint64 lastLtcNs = 0;
    quint64 ltcSeq = 0;

    // ── Recording (capture thread side) ─────────────────────────────────
    std::atomic<bool> recordRequested{ false };
    std::atomic<bool> recordActive{ false };
    std::atomic<qint64> fileFrames{ 0 };
    std::atomic<qint64> pendingSilenceA{ 0 };
    std::atomic<qint64> recStartDev{ -1 };
    std::atomic<qint64> recStartNs{ 0 };
    std::atomic<qint64> recStartWallMs{ 0 };
    qint64 pendingSilence = 0;
    bool inDropout = false;
    qint64 dropoutStart = 0, dropoutLost = 0;
    std::mutex dropMutex;
    QVector<DropoutEvent> newDrops;
    std::unique_ptr<SpscRing> ring;
    int recChannels = 0;

    // ── Writer ──────────────────────────────────────────────────────────
    std::unique_ptr<BwfWriter> writer;
    // alsoPerChannelFiles: one mono writer per recorded channel (writer thread).
    std::vector<std::unique_ptr<BwfWriter>> chanWriters;
    std::thread writerThread;
    std::atomic<bool> writerStop{ false };
    std::atomic<bool> writerFailed{ false };
    std::mutex writerErrMutex;
    QString writerError;
    std::atomic<qint64> bytesOnDisk{ 0 };

    // ── The take (GUI) ──────────────────────────────────────────────────
    TakeMeta meta;
    RecorderSettings settings;
    RecorderSettings armedSettings;
    std::unique_ptr<QLockFile> lock;
    bool tcResolved = false;
    qint64 tcDeadlineNs = 0;
    int dropoutCount = 0;
    bool diskWarned = false;
    bool jsonDirty = false;
    qint64 lastJsonNs = 0, lastDiskNs = 0, lastGapNs = 0;
    qint64 lastDeficit = 0;
    bool gapBaseline = false;
    quint64 ltcSeqSeen = 0;
    double ltcOffsetBaseline = 0;
    bool extWasLocked = true;
    bool haveTake = false;
    qint64 lastLiveMarker = 0;

    MtcInput mtc;
    QTimer timer;
    bool monitoring = false;
    RecorderSettings monitorSettings;
    bool resumeMonitoring = false;
    quint64 permSerial = 0;

    // ────────────────────────────────────────────────────────────────────

    void setState(State s)
    {
        if (q->m_state == s) return;
        q->m_state = s;
        emit q->stateChanged(s);
    }

    bool fail(const QString &err)
    {
        q->m_lastError = err;
        setState(State::Failed);
        emit q->errorOccurred(err);
        return false;
    }

    Perm micPermission(std::function<void()> onGranted)
    {
#if defined(Q_OS_MACOS) && QT_CONFIG(permissions)
        if (testing::hooks().sourceFactory) return Perm::Go;
        auto *app = QCoreApplication::instance();
        if (!app) return Perm::Go;
        QMicrophonePermission p;
        switch (app->checkPermission(p)) {
        case Qt::PermissionStatus::Granted:
            return Perm::Go;
        case Qt::PermissionStatus::Undetermined: {
            const quint64 serial = ++permSerial;
            app->requestPermission(p, q, [this, serial, onGranted](const QPermission &perm) {
                if (serial != permSerial) return;
                if (perm.status() == Qt::PermissionStatus::Granted) {
                    onGranted();
                } else {
                    if (q->m_state == State::Arming) setState(State::Idle);
                    fail(QObject::tr("Microphone access was denied. Allow quewi under "
                                     "System Settings > Privacy & Security > Microphone."));
                }
            });
            q->m_lastError = QObject::tr("Waiting for you to allow microphone access in the macOS prompt.");
            return Perm::Waiting;
        }
        case Qt::PermissionStatus::Denied:
            q->m_lastError = QObject::tr("Microphone access is turned off for quewi. Allow it under "
                                         "System Settings > Privacy & Security > Microphone.");
            return Perm::Denied;
        }
#else
        Q_UNUSED(onGranted);
#endif
        return Perm::Go;
    }

    // ── Capture ─────────────────────────────────────────────────────────

    bool configure(const RecorderSettings &s, InputDevice *devOut, QString *err)
    {
        InputDevice dev;
        if (!resolveDevice(s.deviceId, &dev)) {
            *err = QObject::tr("The chosen input device isn't connected.");
            return false;
        }
        const QVector<int> chans = resolvedChannels(s, dev);
        if (chans.isEmpty()) {
            *err = QObject::tr("No channels to record.");
            return false;
        }
        pick.clear();
        for (int c : chans) {
            if (c < 1 || c > dev.maxChannels) {
                *err = QObject::tr("Channel %1 is out of range — %2 has %3 channels.").arg(c).arg(dev.name).arg(dev.maxChannels);
                return false;
            }
            pick.push_back(c - 1);
        }
        ltcIndex = (s.tcSource == TimecodeSource::Ltc && s.ltcChannel >= 1 && s.ltcChannel <= dev.maxChannels)
                       ? s.ltcChannel - 1 : -1;
        sampleRate = s.sampleRate > 0 ? s.sampleRate : 48000;
        peakCount = int(pick.size());
        peaks = std::make_unique<std::atomic<float>[]>(size_t(peakCount));
        for (int i = 0; i < peakCount; ++i) peaks[size_t(i)].store(0.f);
        localPeak.assign(size_t(peakCount), 0.f);
        if (devOut) *devOut = dev;
        return true;
    }

    bool openCapture(const RecorderSettings &s, QString *err)
    {
        InputDevice dev;
        if (!configure(s, &dev, err)) return false;
        devFrames = 0;
        captureStartNs = 0;
        lastBlockNs = 0;
        ltc = LtcDecoder(sampleRate);
        {
            std::lock_guard lk(ltcMutex);
            haveLtc = false;
            lastLtcNs = 0;
            ltcSeq = 0;
        }
        int needed = 1;
        for (int p : pick) needed = std::max(needed, p + 1);
        if (ltcIndex >= 0) needed = std::max(needed, ltcIndex + 1);
        source = testing::hooks().sourceFactory ? testing::hooks().sourceFactory() : makeQtCaptureSource();
        if (!source->start(dev.id, sampleRate, needed,
                           [this](const float *in, qint64 frames, int ch) { onAudio(in, frames, ch); }, err)) {
            source.reset();
            return false;
        }
        return true;
    }

    void closeCapture()
    {
        if (source) {
            source->stop();
            source.reset();
        }
    }

    // Capture thread.
    void onAudio(const float *in, qint64 frames, int ch)
    {
        if (frames <= 0 || ch <= 0) return;
        const qint64 now = steadyNowNs();
        if (captureStartNs.load(std::memory_order_relaxed) == 0)
            captureStartNs = now - frames * 1'000'000'000LL / sampleRate;

        if (ltcIndex >= 0 && ltcIndex < ch) {
            ltcOut.clear();
            ltc.feed(in + ltcIndex, frames, ch, ltcOut);
            if (!ltcOut.empty()) {
                std::lock_guard lk(ltcMutex);
                lastLtc = ltcOut.back();
                haveLtc = true;
                lastLtcNs = now;
                ++ltcSeq;
            }
        }

        const size_t N = pick.size();
        scratch.resize(size_t(frames) * N);
        std::fill(localPeak.begin(), localPeak.end(), 0.f);
        for (qint64 f = 0; f < frames; ++f) {
            const float *row = in + f * ch;
            float *out = scratch.data() + size_t(f) * N;
            for (size_t c = 0; c < N; ++c) {
                const int idx = pick[c];
                const float v = idx < ch ? row[idx] : 0.f;
                out[c] = v;
                const float a = std::fabs(v);
                if (a > localPeak[c]) localPeak[c] = a;
            }
        }
        for (size_t c = 0; c < N; ++c) atomicMax(peaks[c], localPeak[c]);

        const qint64 dev0 = devFrames.load(std::memory_order_relaxed);
        if (recordRequested.load(std::memory_order_acquire) && ring) {
            if (!recordActive.load(std::memory_order_relaxed)) {
                recStartDev = dev0;
                recStartNs = now - frames * 1'000'000'000LL / sampleRate;
                recStartWallMs = QDateTime::currentMSecsSinceEpoch() - frames * 1000 / sampleRate;
                pendingSilence = 0;
                inDropout = false;
                fileFrames = 0;
                recordActive = true;
            }
            qint64 freeFrames = qint64(ring->freeSpace() / N);
            if (pendingSilence > 0) {
                // Fill what the ring lost with silence first, so the file keeps time.
                const qint64 z = std::min(pendingSilence, std::max<qint64>(0, freeFrames - frames));
                if (z > 0) {
                    ring->pushZeros(size_t(z) * N);
                    fileFrames.fetch_add(z);
                    pendingSilence -= z;
                    freeFrames -= z;
                }
            }
            if (pendingSilence == 0 && freeFrames >= frames) {
                ring->push(scratch.data(), size_t(frames) * N);
                fileFrames.fetch_add(frames);
                if (inDropout) {
                    std::lock_guard lk(dropMutex);
                    newDrops.append({ dropoutStart, dropoutLost, QStringLiteral("overflow") });
                    inDropout = false;
                }
            } else {
                if (!inDropout) {
                    inDropout = true;
                    dropoutStart = fileFrames.load() + pendingSilence;
                    dropoutLost = 0;
                }
                pendingSilence += frames;
                dropoutLost += frames;
            }
            pendingSilenceA = pendingSilence;
        }
        devFrames.fetch_add(frames);
        lastBlockNs = now;
    }

    // ── Writer thread ───────────────────────────────────────────────────

    void writerLoop()
    {
        const size_t N = size_t(recChannels);
        const size_t chunkFrames = size_t(std::max(1024, sampleRate / 10));
        std::vector<float> buf(chunkFrames * N);
        std::vector<float> mono(chunkFrames);
        const qint64 patchNs = qint64(testing::hooks().sizePatchMs) * 1'000'000;
        qint64 lastPatch = steadyNowNs();
        auto failWith = [this](const QString &e) {
            std::lock_guard lk(writerErrMutex);
            writerError = e;
            writerFailed = true;
        };
        for (;;) {
            const size_t got = ring->pop(buf.data(), chunkFrames * N);
            if (got > 0) {
                const size_t frames = got / N;
                if (!writer->writeFrames(buf.data(), qint64(frames))) { failWith(writer->errorString()); break; }
                bool chanOk = true;
                for (size_t c = 0; c < chanWriters.size() && chanOk; ++c) {
                    for (size_t f = 0; f < frames; ++f) mono[f] = buf[f * N + c];
                    if (!chanWriters[c]->writeFrames(mono.data(), qint64(frames))) {
                        failWith(chanWriters[c]->errorString());
                        chanOk = false;
                    }
                }
                if (!chanOk) break;
                bytesOnDisk = writer->dataBytes();
                if (const int stall = testing::writerStallMs().load(); stall > 0)
                    std::this_thread::sleep_for(std::chrono::milliseconds(stall));
            } else {
                if (writerStop.load()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            const qint64 now = steadyNowNs();
            if (now - lastPatch >= patchNs) {
                if (!writer->patchSizes()) { failWith(writer->errorString()); break; }
                bool chanOk = true;
                for (auto &cw : chanWriters)
                    if (!cw->patchSizes()) { failWith(cw->errorString()); chanOk = false; break; }
                if (!chanOk) break;
                lastPatch = now;
            }
        }
    }

    // ── Positions / timecode ────────────────────────────────────────────

    qint64 nowFilePosition() const
    {
        const qint64 base = fileFrames.load() + pendingSilenceA.load();
        const qint64 lb = lastBlockNs.load();
        if (!recordActive.load() || lb == 0) return base;
        const qint64 extra = (steadyNowNs() - lb) * sampleRate / 1'000'000'000LL;
        return base + std::clamp<qint64>(extra, 0, sampleRate / 2);
    }

    quint64 todReference(qint64 wallMs) const
    {
        const QDateTime w = QDateTime::fromMSecsSinceEpoch(wallMs);
        return quint64(w.time().msecsSinceStartOfDay()) * quint64(meta.sampleRate) / 1000u;
    }

    void fallBackToTimeOfDay(const QString &why)
    {
        meta.tcUsed = TimecodeSource::TimeOfDay;
        meta.timeReference = todReference(recStartWallMs.load() ? recStartWallMs.load() : meta.startLocal.toMSecsSinceEpoch());
        meta.tcNote = why;
        meta.log << why;
        tcResolved = true;
        recomputeMarkerTimecodes();
        Marker m;
        m.kind = QStringLiteral("tc");
        m.name = QObject::tr("%1 not found — time of day used").arg(meta::sourceLabel(meta.tcChosen));
        addMarkerInternal(m, 0);
    }

    void recomputeMarkerTimecodes()
    {
        for (auto &m : meta.markers) m.timecode = meta::timecodeAt(meta, m.sample);
        jsonDirty = true;
    }

    void resolveTimecode(bool force)
    {
        if (tcResolved) return;
        const qint64 d0 = recStartDev.load();
        const qint64 now = steadyNowNs();
        if (d0 < 0 && !force) return;          // no audio yet
        if (recStartWallMs.load() > 0) {
            meta.startLocal = QDateTime::fromMSecsSinceEpoch(recStartWallMs.load());
            meta.startUtc = meta.startLocal.toUTC();
        }
        const int sr = meta.sampleRate;
        const auto rate = meta.tcRate;
        switch (meta.tcChosen) {
        case TimecodeSource::TimeOfDay:
            meta.tcUsed = TimecodeSource::TimeOfDay;
            meta.timeReference = todReference(recStartWallMs.load() ? recStartWallMs.load() : meta.startLocal.toMSecsSinceEpoch());
            break;
        case TimecodeSource::FreeRun: {
            qint64 f = 0;
            Timecode::parse(meta.freeRunStart, rate, &f);
            meta.tcUsed = TimecodeSource::FreeRun;
            meta.timeReference = Timecode::samplesSinceMidnight(f, rate, sr);
            break;
        }
        case TimecodeSource::Ltc: {
            LtcFrame lf;
            bool have;
            quint64 seq;
            {
                std::lock_guard lk(ltcMutex);
                have = haveLtc;
                lf = lastLtc;
                seq = ltcSeq;
            }
            qint64 f = 0;
            if (have && d0 >= 0 && ltcFrameCount(lf, rate, &f)) {
                double ref = double(Timecode::samplesSinceMidnight(f, rate, sr)) + (double(d0) - lf.startSample);
                const double day = 86400.0 * sr;
                if (ref < 0) ref += day;
                meta.tcUsed = TimecodeSource::Ltc;
                meta.timeReference = quint64(std::llround(ref));
                ltcSeqSeen = seq;
                ltcOffsetBaseline = 0;
                extWasLocked = true;
                meta.log << QObject::tr("LTC locked: the first sample is %1").arg(meta::startTimecode(meta));
            } else if (force || now >= tcDeadlineNs) {
                fallBackToTimeOfDay(QObject::tr("No LTC was coming in on channel %1 when recording started — "
                                                "the timecode is the time of day.").arg(meta.ltcChannel));
                return;
            } else {
                return;
            }
            break;
        }
        case TimecodeSource::Mtc: {
            MtcTime t;
            qint64 at = 0;
            qint64 f = 0;
            const bool fresh = mtc.latest(&t, &at) && (force || now - at < 1'000'000'000LL);
            if (fresh && d0 >= 0 && MtcDecoder::currentFrames(t, rate, &f)) {
                double ref = double(Timecode::samplesSinceMidnight(f, rate, sr))
                           + double(recStartNs.load() - at) * sr / 1e9;
                if (ref < 0) ref += 86400.0 * sr;
                meta.tcUsed = TimecodeSource::Mtc;
                meta.timeReference = quint64(std::llround(ref));
                extWasLocked = true;
                meta.log << QObject::tr("MTC locked: the first sample is %1").arg(meta::startTimecode(meta));
            } else if (force || now >= tcDeadlineNs) {
                fallBackToTimeOfDay(QObject::tr("No MTC was coming in from “%1” when recording started — "
                                                "the timecode is the time of day.").arg(meta.mtcPort));
                return;
            } else {
                return;
            }
            break;
        }
        }
        tcResolved = true;
        recomputeMarkerTimecodes();
    }

    bool externalLocked() const
    {
        const qint64 now = steadyNowNs();
        // The source that was asked for: after a fall back to time of day an
        // absent LTC/MTC still reads as not locked.
        const auto src = q->m_state == State::Recording ? meta.tcChosen
                         : (monitoring ? monitorSettings.tcSource : TimecodeSource::TimeOfDay);
        if (src == TimecodeSource::Ltc) {
            std::lock_guard lk(ltcMutex);
            return haveLtc && now - lastLtcNs < 500'000'000LL;
        }
        if (src == TimecodeSource::Mtc) return mtc.locked(now);
        return true;
    }

    void trackExternal()
    {
        if (!tcResolved) return;
        if (meta.tcUsed == TimecodeSource::Ltc) {
            LtcFrame lf;
            quint64 seq;
            {
                std::lock_guard lk(ltcMutex);
                lf = lastLtc;
                seq = ltcSeq;
            }
            qint64 f = 0;
            if (seq != ltcSeqSeen && ltcFrameCount(lf, meta.tcRate, &f)) {
                ltcSeqSeen = seq;
                const double d0 = double(recStartDev.load());
                const double predicted = double(meta.timeReference) + (lf.startSample - d0);
                const double off = double(Timecode::samplesSinceMidnight(f, meta.tcRate, meta.sampleRate)) - predicted;
                const double perFrame = meta.sampleRate / Timecode::fps(meta.tcRate);
                if (std::fabs(off - ltcOffsetBaseline) > 1.5 * perFrame) {
                    ltcOffsetBaseline = off;
                    Marker m;
                    m.kind = QStringLiteral("tc");
                    m.name = QObject::tr("LTC jumped to %1").arg(Timecode::format(f, meta.tcRate));
                    addMarkerInternal(m, std::max<qint64>(0, qint64(lf.startSample - d0)));
                }
            }
        }
        if (meta.tcUsed == TimecodeSource::Ltc || meta.tcUsed == TimecodeSource::Mtc) {
            const bool locked = externalLocked();
            if (locked != extWasLocked) {
                extWasLocked = locked;
                Marker m;
                m.kind = QStringLiteral("tc");
                m.name = locked ? QObject::tr("%1 back").arg(meta::sourceLabel(meta.tcUsed))
                                : QObject::tr("%1 lost").arg(meta::sourceLabel(meta.tcUsed));
                addMarkerInternal(m, -1);
            }
        }
    }

    // ── Markers / dropouts ──────────────────────────────────────────────

    void addMarkerInternal(Marker m, qint64 sample)
    {
        if (sample < 0) {
            // Interpolated from the last block, so keep live markers in order
            // even when a block lands between two calls.
            sample = std::max(nowFilePosition(), lastLiveMarker);
            lastLiveMarker = sample;
        }
        m.sample = sample;
        m.seconds = meta.sampleRate > 0 ? double(m.sample) / meta.sampleRate : 0.0;
        m.timecode = meta::timecodeAt(meta, m.sample);
        if (m.kind.isEmpty()) m.kind = QStringLiteral("manual");
        if (m.name.isEmpty()) m.name = meta::markerName(m);
        meta.markers.append(m);
        jsonDirty = true;
        emit q->markerAdded(m);
    }

    void handleDropout(const DropoutEvent &ev)
    {
        ++dropoutCount;
        meta.dropouts.append(ev);
        const int ms = meta.sampleRate > 0 ? int(ev.frames * 1000 / meta.sampleRate) : 0;
        Marker m;
        m.kind = QStringLiteral("dropout");
        m.name = ev.kind == QLatin1String("gap")
                     ? QObject::tr("Input gap (about %1 ms)").arg(ms)
                     : QObject::tr("Dropout — the drive fell behind (%1 ms filled with silence)").arg(ms);
        meta.log << m.name + QStringLiteral(" at ") + meta::timecodeAt(meta, ev.sample);
        addMarkerInternal(m, ev.sample);
        emit q->dropout(dropoutCount);
    }

    void collectDropouts()
    {
        QVector<DropoutEvent> evs;
        {
            std::lock_guard lk(dropMutex);
            evs.swap(newDrops);
        }
        for (const auto &e : evs) handleDropout(e);
    }

    void writeJsonNow()
    {
        meta.frames = writer ? writer->framesWritten() : meta.frames;
        meta.dataBytes = bytesOnDisk.load();
        meta::writeJson(meta, nullptr);
        jsonDirty = false;
        lastJsonNs = steadyNowNs();
    }

    // ── Start / stop ────────────────────────────────────────────────────

    bool begin(const RecorderSettings &s)
    {
        resumeMonitoring = monitoring;
        closeCapture();
        monitoring = false;
        mtc.close();

        QString err;
        InputDevice dev;
        if (!configure(s, &dev, &err)) return fail(err);

        settings = s;
        const QDateTime now = QDateTime::currentDateTime();
        meta = TakeMeta{};
        meta.wavPath = ShowRecorder::nextFilePath(s, now);
        static const QRegularExpression takeRe(QStringLiteral(" T(\\d+)\\.wav$"));
        meta.take = takeRe.match(meta.wavPath).captured(1).toInt();
        meta.deviceId = dev.id;
        meta.deviceName = dev.name;
        meta.sampleRate = sampleRate;
        meta.format = s.format;
        meta.channels = resolvedChannels(s, dev);
        for (int i = 0; i < meta.channels.size(); ++i) {
            const QString n = s.channelNames.value(i).trimmed();
            meta.channelNames << (n.isEmpty() ? QStringLiteral("Ch %1").arg(meta.channels[i]) : n);
        }
        meta.info = s.info;
        meta.tcChosen = meta.tcUsed = s.tcSource;
        meta.tcRate = s.tcRate;
        meta.freeRunStart = s.freeRunStart;
        meta.ltcChannel = s.ltcChannel;
        meta.mtcPort = s.mtcPort;
        meta.startLocal = now;
        meta.startUtc = now.toUTC();
        meta.timeReference = todReference(now.toMSecsSinceEpoch());   // provisional
        meta.quewiVersion = appVersion();
        meta.fileUid = meta::makeUid();
        meta.familyUid = meta::makeUid();
        meta.originatorReference = (QStringLiteral("QW") + meta::makeUid()).left(32);
        meta.umid = meta::makeUmid();
        meta.codingHistory = QStringLiteral("A=PCM,F=%1,W=%2,M=multi,T=quewi %3;%4%5\r\n")
                                 .arg(sampleRate)
                                 .arg(s.format == SampleFormat::Float32 ? 32 : 24)
                                 .arg(meta.quewiVersion, dev.name,
                                      s.format == SampleFormat::Float32 ? QStringLiteral(";float") : QString());
        meta.freeAtStart = ShowRecorder::freeBytes(s.folder);
        meta.log << QObject::tr("Recording started: %1 channels at %2 Hz from %3")
                        .arg(meta.channels.size()).arg(sampleRate).arg(dev.name);

        lock = std::make_unique<QLockFile>(meta::sidecarPath(meta.wavPath, QStringLiteral("quewirec.lock")));
        lock->setStaleLockTime(0);
        lock->tryLock(0);

        BwfFormat fmt;
        fmt.channels = int(meta.channels.size());
        fmt.sampleRate = sampleRate;
        fmt.isFloat = s.format == SampleFormat::Float32;
        recChannels = fmt.channels;

        qint64 ringFrames = testing::hooks().ringFrames;
        if (ringFrames <= 0) {
            ringFrames = qint64(sampleRate) * 8;
            const qint64 maxFloats = 32LL * 1024 * 1024;       // 128 MB
            ringFrames = std::min(ringFrames, maxFloats / recChannels);
        }
        ring = std::make_unique<SpscRing>(size_t(ringFrames) * size_t(recChannels));

        writer = std::make_unique<BwfWriter>();
        if (testing::hooks().rf64Threshold > 0) writer->setRf64Threshold(testing::hooks().rf64Threshold);
        if (!writer->open(meta.wavPath, fmt, meta::bext(meta), meta::ixml(meta), kIxmlReserve,
                          meta::infoChunk(meta), &err)) {
            writer.reset();
            ring.reset();
            lock.reset();
            return fail(err);
        }
        chanWriters.clear();
        if (s.alsoPerChannelFiles) {
            BwfFormat mono = fmt;
            mono.channels = 1;
            for (int i = 0; i < fmt.channels; ++i) {
                const QString path = meta::channelFilePath(meta.wavPath, i, meta.channelNames.value(i));
                const TakeMeta cm = meta::channelFileMeta(meta, i, path);
                auto w = std::make_unique<BwfWriter>();
                if (testing::hooks().rf64Threshold > 0) w->setRf64Threshold(testing::hooks().rf64Threshold);
                QString cErr;
                if (!w->open(path, mono, meta::bext(cm), meta::ixml(cm), kIxmlReserve, meta::infoChunk(cm), &cErr)) {
                    for (auto &cw : chanWriters) {
                        const QString p = cw->path();
                        cw->abandon();
                        QFile::remove(p);
                    }
                    chanWriters.clear();
                    writer->abandon();
                    writer.reset();
                    QFile::remove(meta.wavPath);
                    ring.reset();
                    lock.reset();
                    return fail(QObject::tr("Couldn't create the file for channel %1: %2").arg(i + 1).arg(cErr));
                }
                meta.channelFiles << QFileInfo(path).fileName();
                chanWriters.push_back(std::move(w));
            }
        }
        meta::writeJson(meta, nullptr);

        fileFrames = 0;
        pendingSilenceA = 0;
        recStartDev = -1;
        recStartNs = 0;
        recStartWallMs = 0;
        recordActive = false;
        writerStop = false;
        writerFailed = false;
        bytesOnDisk = 0;
        {
            std::lock_guard lk(dropMutex);
            newDrops.clear();
        }
        dropoutCount = 0;
        diskWarned = false;
        tcResolved = false;
        extWasLocked = true;
        gapBaseline = false;
        lastDeficit = 0;
        tcDeadlineNs = steadyNowNs() + qint64(testing::hooks().tcGraceMs) * 1'000'000;
        lastJsonNs = lastDiskNs = lastGapNs = steadyNowNs();
        haveTake = true;
        lastLiveMarker = 0;

        if (s.tcSource == TimecodeSource::Mtc) {
            QString mErr;
            if (!mtc.open(s.mtcPort, &mErr)) meta.log << mErr;
        }

        writerThread = std::thread([this] { writerLoop(); });
        recordRequested = true;
        if (!openCapture(s, &err)) {
            recordRequested = false;
            writerStop = true;
            if (writerThread.joinable()) writerThread.join();
            writer->abandon();
            writer.reset();
            for (auto &cw : chanWriters) {
                const QString p = cw->path();
                cw->abandon();
                QFile::remove(p);
            }
            chanWriters.clear();
            ring.reset();
            QFile::remove(meta.wavPath);
            QFile::remove(meta::sidecarPath(meta.wavPath, QStringLiteral("quewirec")));
            lock.reset();
            mtc.close();
            haveTake = false;
            return fail(err);
        }
        setState(State::Recording);
        timer.start();
        return true;
    }

    void finish(const QString &reason)
    {
        if (q->m_state == State::Arming) {
            ++permSerial;
            setState(State::Idle);
            return;
        }
        if (q->m_state != State::Recording) return;
        setState(State::Stopping);
        timer.stop();

        recordRequested = false;
        closeCapture();                       // capture thread gone: its state is ours now
        if (inDropout) {
            std::lock_guard lk(dropMutex);
            newDrops.append({ dropoutStart, dropoutLost, QStringLiteral("overflow") });
            inDropout = false;
        }
        collectDropouts();

        writerStop = true;
        if (writerThread.joinable()) writerThread.join();
        recordActive = false;

        if (!tcResolved) resolveTimecode(true);
        mtc.close();

        meta.frames = writer->framesWritten();
        meta.dataBytes = writer->dataBytes();
        meta.freeAtEnd = ShowRecorder::freeBytes(settings.folder);
        meta.endReason = reason.isEmpty() ? QStringLiteral("Stopped") : reason;
        meta.log << QObject::tr("Recording ended: %1").arg(meta.endReason);
        std::stable_sort(meta.markers.begin(), meta.markers.end(),
                         [](const Marker &a, const Marker &b) { return a.sample < b.sample; });

        QString err;
        bool ok = !writerFailed.load();
        if (!ok) {
            std::lock_guard lk(writerErrMutex);
            err = writerError;
        }
        writer->patchBext(meta::bext(meta));
        const auto cues = meta::cuePoints(meta);
        const bool fin = writer->finalize(cues, meta::ixml(meta));
        if (!fin && err.isEmpty()) err = writer->errorString();
        // The per-channel copies: a failure is reported, but the take itself
        // (the one file with every stem) is what "finalized" is about.
        for (size_t i = 0; i < chanWriters.size(); ++i) {
            auto &cw = chanWriters[i];
            const TakeMeta cm = meta::channelFileMeta(meta, int(i), cw->path());
            cw->patchBext(meta::bext(cm));
            if (!cw->finalize(cues, meta::ixml(cm))) {
                if (err.isEmpty()) err = cw->errorString();
                ok = false;
            }
        }
        chanWriters.clear();
        meta.finalized = fin;
        QString sideErr;
        if (!meta::writeSidecars(meta, &sideErr) && err.isEmpty()) err = sideErr;
        writer.reset();
        ring.reset();
        lock.reset();

        setState(fin ? State::Idle : State::Failed);
        if (!fin || !ok) {
            q->m_lastError = err;
            emit q->errorOccurred(err);
        }
        emit q->stopped(meta.wavPath, reason);

        if (resumeMonitoring) {
            resumeMonitoring = false;
            q->startMonitoring(monitorSettings);
        }
    }

    void tick()
    {
        if (q->m_state != State::Recording) return;
        const qint64 now = steadyNowNs();
        collectDropouts();

        if (writerFailed.load()) {
            QString e;
            {
                std::lock_guard lk(writerErrMutex);
                e = writerError;
            }
            finish(QObject::tr("Recording stopped: couldn't write to the drive — %1").arg(e));
            return;
        }
        if (source) {
            const QString e = source->runtimeError();
            if (!e.isEmpty()) {
                finish(QObject::tr("Recording stopped: %1").arg(e));
                return;
            }
        }

        if (!tcResolved) resolveTimecode(false);
        else trackExternal();

        // Device gaps: delivered frames falling behind the clock all at once.
        if (now - lastGapNs >= 1'000'000'000LL) {
            lastGapNs = now;
            const qint64 cs = captureStartNs.load();
            if (cs > 0) {
                const qint64 expected = (now - cs) * sampleRate / 1'000'000'000LL;
                const qint64 deficit = expected - devFrames.load();
                if (gapBaseline && deficit - lastDeficit > sampleRate / 4)
                    handleDropout({ nowFilePosition(), deficit - lastDeficit, QStringLiteral("gap") });
                lastDeficit = deficit;
                gapBaseline = true;
            }
        }

        if (now - lastDiskNs >= 1'000'000'000LL) {
            lastDiskNs = now;
            const qint64 free = ShowRecorder::freeBytes(settings.folder);
            if (free >= 0) {
                const qint64 bps = ShowRecorder::bytesPerSecond(settings);
                const double secs = bps > 0 ? double(std::max<qint64>(0, free - kReserveBytes)) / double(bps) : 0.0;
                if (free < kReserveBytes) {
                    finish(QObject::tr("Stopped: less than 1 GB left on the drive."));
                    return;
                }
                if (secs < kWarnSeconds && !diskWarned) {
                    diskWarned = true;
                    meta.log << QObject::tr("Low disk: about %1 minutes left").arg(int(secs / 60));
                    jsonDirty = true;
                    emit q->diskLow(secs);
                }
            }
        }

        if ((jsonDirty && now - lastJsonNs >= 1'000'000'000LL) || now - lastJsonNs >= 10'000'000'000LL)
            writeJsonNow();
    }
};

// ═════════════════════════════════════════════════════════════════════════

ShowRecorder::ShowRecorder(QObject *parent)
    : QObject(parent), d(std::make_unique<Impl>(this))
{
}

ShowRecorder::~ShowRecorder()
{
    if (m_state == State::Recording) d->finish(tr("quewi closed"));
    d->closeCapture();
    d->mtc.close();
}

QVector<InputDevice> ShowRecorder::inputDevices()
{
    if (testing::hooks().useDevices) return testing::hooks().devices;
    QVector<InputDevice> out;
    const QAudioDevice def = QMediaDevices::defaultAudioInput();
    for (const auto &d : QMediaDevices::audioInputs()) {
        InputDevice x;
        x.id = d.id();
        x.name = d.description();
        x.maxChannels = d.maximumChannelCount();
        for (int r : { 44100, 48000, 88200, 96000, 176400, 192000 })
            if (r >= d.minimumSampleRate() && r <= d.maximumSampleRate()) x.sampleRates << r;
        const int pref = d.preferredFormat().sampleRate();
        x.preferredRate = pref > 0 ? pref : 48000;
        x.isDefault = !def.isNull() && d.id() == def.id();
        out << x;
    }
    return out;
}

QString ShowRecorder::whyNot(const RecorderSettings &s) const
{
    const QString folder = s.folder.trimmed();
    if (folder.isEmpty()) return tr("Choose a folder to save the recording in.");
    const QFileInfo fi(folder);
    if (!fi.exists() || !fi.isDir())
        return tr("The folder “%1” isn't there — is the drive plugged in?").arg(QDir::toNativeSeparators(folder));
    {
        QTemporaryFile probe(QDir(folder).filePath(QStringLiteral(".quewi-write-test-XXXXXX")));
        if (!probe.open() || probe.write("x", 1) != 1)
            return tr("quewi can't write to “%1” — check the drive isn't locked or read-only.")
                .arg(QDir::toNativeSeparators(folder));
    }

#if defined(Q_OS_MACOS) && QT_CONFIG(permissions)
    // Refused microphone access means CoreAudio hands quewi silence (or
    // nothing) — every meter flat, a take of zeros. Say why up front.
    if (!testing::hooks().sourceFactory) {
        if (auto *app = QCoreApplication::instance();
            app && app->checkPermission(QMicrophonePermission{}) == Qt::PermissionStatus::Denied)
            return tr("Microphone access is turned off for quewi. Allow it under "
                      "System Settings > Privacy & Security > Microphone.");
    }
#endif

    InputDevice dev;
    if (!resolveDevice(s.deviceId, &dev)) {
        return inputDevices().isEmpty()
                   ? tr("No audio input found — connect the console's USB or Dante device.")
                   : tr("The chosen input device isn't connected.");
    }
    if (dev.maxChannels <= 0) return tr("“%1” has no input channels.").arg(dev.name);
    const QVector<int> chans = resolvedChannels(s, dev);
    if (chans.isEmpty()) return tr("Choose at least one channel to record.");
    if (chans.size() > kMaxChannels) return tr("quewi records up to %1 channels at once.").arg(kMaxChannels);
    for (int c : chans)
        if (c < 1 || c > dev.maxChannels)
            return tr("Channel %1 is out of range — “%2” has %3 channels.").arg(c).arg(dev.name).arg(dev.maxChannels);
    if (s.sampleRate <= 0) return tr("Choose a sample rate.");
    if (!dev.sampleRates.isEmpty() && !dev.sampleRates.contains(s.sampleRate))
        return tr("“%1” doesn't run at %2 Hz.").arg(dev.name).arg(s.sampleRate);

    switch (s.tcSource) {
    case TimecodeSource::Ltc:
        if (s.ltcChannel < 1 || s.ltcChannel > dev.maxChannels)
            return tr("The LTC channel (%1) is out of range — “%2” has %3 channels.")
                .arg(s.ltcChannel).arg(dev.name).arg(dev.maxChannels);
        break;
    case TimecodeSource::Mtc:
        if (s.mtcPort.trimmed().isEmpty()) return tr("Choose the MIDI input that carries MTC.");
        break;
    case TimecodeSource::FreeRun:
        if (!Timecode::parse(s.freeRunStart, s.tcRate, nullptr))
            return tr("“%1” isn't a valid start timecode at %2.").arg(s.freeRunStart, Timecode::rateLabel(s.tcRate));
        break;
    case TimecodeSource::TimeOfDay:
        break;
    }

    const qint64 free = freeBytes(folder);
    const qint64 bps = bytesPerSecond(s);
    if (free >= 0 && free - kReserveBytes < bps * 60)
        return tr("Only %1 free on that drive — not enough for a minute of recording (quewi stops at 1 GB free).")
            .arg(QLocale().formattedDataSize(free));
    return {};
}

qint64 ShowRecorder::bytesPerSecond(const RecorderSettings &s)
{
    int n = int(s.channels.size());
    if (n == 0) {
        InputDevice dev;
        if (resolveDevice(s.deviceId, &dev)) n = qMin(dev.maxChannels, kMaxChannels);
    }
    return qint64(qMax(0, s.sampleRate)) * n * (s.format == SampleFormat::Float32 ? 4 : 3);
}

qint64 ShowRecorder::freeBytes(const QString &folder)
{
    if (testing::hooks().freeBytes) return testing::hooks().freeBytes(folder);
    if (folder.isEmpty() || !QFileInfo::exists(folder)) return -1;
    QStorageInfo si(folder);
    if (!si.isValid() || !si.isReady()) return -1;
    return si.bytesAvailable();
}

double ShowRecorder::secondsLeft(const RecorderSettings &s)
{
    const qint64 free = freeBytes(s.folder);
    const qint64 bps = bytesPerSecond(s);
    if (free < 0 || bps <= 0) return 0.0;
    return double(std::max<qint64>(0, free - kReserveBytes)) / double(bps);
}

QString ShowRecorder::nextFilePath(const RecorderSettings &s, const QDateTime &when)
{
    QStringList parts;
    const QString show = cleanName(s.info.show);
    parts << (show.isEmpty() ? QStringLiteral("Recording") : show);
    parts << when.toString(QStringLiteral("yyyy-MM-dd"));
    const QString perf = cleanName(s.info.performance);
    if (!perf.isEmpty()) parts << perf;
    const QString prefix = parts.join(QLatin1Char(' '));
    const QDir dir(s.folder);
    for (int take = 1;; ++take) {
        const QString base = QStringLiteral("%1 T%2").arg(prefix).arg(take);
        if (!QFileInfo::exists(dir.filePath(base + QStringLiteral(".wav")))
            && !QFileInfo::exists(dir.filePath(base + QStringLiteral(".quewirec"))))
            return dir.filePath(base + QStringLiteral(".wav"));
    }
}

bool ShowRecorder::startMonitoring(const RecorderSettings &s)
{
    if (m_state == State::Recording || m_state == State::Arming || m_state == State::Stopping) return false;
    const Perm p = d->micPermission([this, s] { startMonitoring(s); });
    if (p == Perm::Waiting) return false;
    if (p == Perm::Denied) {
        emit errorOccurred(m_lastError);
        return false;
    }
    stopMonitoring();
    QString err;
    if (!d->openCapture(s, &err)) {
        m_lastError = err;
        emit errorOccurred(err);
        return false;
    }
    if (s.tcSource == TimecodeSource::Mtc && !s.mtcPort.isEmpty()) d->mtc.open(s.mtcPort, nullptr);
    d->monitoring = true;
    d->monitorSettings = s;
    return true;
}

void ShowRecorder::stopMonitoring()
{
    if (!d->monitoring) return;
    d->closeCapture();
    d->mtc.close();
    d->monitoring = false;
}

bool ShowRecorder::isMonitoring() const { return d->monitoring; }

bool ShowRecorder::start(const RecorderSettings &s)
{
    if (m_state == State::Recording || m_state == State::Arming || m_state == State::Stopping) {
        m_lastError = tr("Already recording.");
        return false;
    }
    const QString why = whyNot(s);
    if (!why.isEmpty()) return d->fail(why);

    const Perm p = d->micPermission([this] {
        if (m_state == State::Arming) d->begin(d->armedSettings);
    });
    if (p == Perm::Denied) return d->fail(m_lastError);
    if (p == Perm::Waiting) {
        d->armedSettings = s;
        d->setState(State::Arming);
        return true;
    }
    m_lastError.clear();
    return d->begin(s);
}

void ShowRecorder::stop() { d->finish(QString()); }

QString ShowRecorder::filePath() const { return d->haveTake ? d->meta.wavPath : QString(); }

double ShowRecorder::elapsedSeconds() const
{
    if (m_state == State::Recording && d->sampleRate > 0)
        return double(d->fileFrames.load() + d->pendingSilenceA.load()) / d->sampleRate;
    return d->haveTake ? d->meta.seconds() : 0.0;
}

qint64 ShowRecorder::bytesWritten() const
{
    if (m_state == State::Recording) return d->bytesOnDisk.load();
    return d->haveTake ? d->meta.dataBytes : 0;
}

QString ShowRecorder::currentTimecode() const
{
    if (m_state == State::Recording)
        return meta::timecodeAt(d->meta, d->fileFrames.load() + d->pendingSilenceA.load());
    if (m_state != State::Idle && m_state != State::Failed) return {};
    if (!d->monitoring) return {};
    const auto &s = d->monitorSettings;
    switch (s.tcSource) {
    case TimecodeSource::TimeOfDay:
        return todTimecode(s.tcRate);
    case TimecodeSource::FreeRun: {
        qint64 f = 0;
        return Timecode::parse(s.freeRunStart, s.tcRate, &f) ? Timecode::format(f, s.tcRate) : QString();
    }
    case TimecodeSource::Ltc: {
        std::lock_guard lk(d->ltcMutex);
        const qint64 now = steadyNowNs();
        qint64 f = 0;
        if (!d->haveLtc || now - d->lastLtcNs > 500'000'000LL) return {};
        if (!ltcFrameCount(d->lastLtc, s.tcRate, &f))
            return {};
        return Timecode::format(f + Timecode::framesFromSeconds((now - d->lastLtcNs) / 1e9, s.tcRate), s.tcRate);
    }
    case TimecodeSource::Mtc: {
        MtcTime t;
        qint64 at = 0, f = 0;
        const qint64 now = steadyNowNs();
        if (!d->mtc.latest(&t, &at) || now - at > 500'000'000LL || !MtcDecoder::currentFrames(t, s.tcRate, &f))
            return {};
        return Timecode::format(f + Timecode::framesFromSeconds((now - at) / 1e9, s.tcRate), s.tcRate);
    }
    }
    return {};
}

int ShowRecorder::dropouts() const { return d->dropoutCount; }

bool ShowRecorder::timecodeLocked() const { return d->externalLocked(); }

QVector<float> ShowRecorder::levels()
{
    QVector<float> out(d->peakCount, 0.f);
    if (!d->peaks || (!d->source)) return out;
    for (int i = 0; i < d->peakCount; ++i) out[i] = d->peaks[size_t(i)].exchange(0.f);
    return out;
}

void ShowRecorder::addMarker(Marker m)
{
    if (m_state != State::Recording) return;
    d->addMarkerInternal(std::move(m), -1);
}

void ShowRecorder::addMarker(const QString &kind, const QString &name)
{
    Marker m;
    m.kind = kind;
    m.name = name;
    addMarker(m);
}

QVector<Marker> ShowRecorder::markers() const { return d->haveTake ? d->meta.markers : QVector<Marker>{}; }

// ── Settings ─────────────────────────────────────────────────────────────

RecorderSettings ShowRecorder::loadSettings()
{
    auto st = openSettings();
    QSettings &q = *st;
    RecorderSettings s;
    s.deviceId = QByteArray::fromBase64(q.value(QStringLiteral("record/deviceId")).toString().toLatin1());
    s.sampleRate = q.value(QStringLiteral("record/sampleRate"), 48000).toInt();
    const QString chans = q.value(QStringLiteral("record/channels")).toString();
    for (const auto &c : chans.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        bool ok = false;
        const int n = c.trimmed().toInt(&ok);
        if (ok) s.channels << n;
    }
    s.format = meta::formatFromKey(q.value(QStringLiteral("record/format")).toString());
    s.folder = q.value(QStringLiteral("record/folder")).toString();
    if (s.folder.isEmpty())
        s.folder = QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + QStringLiteral("/quewi Recordings");
    meta::sourceFromKey(q.value(QStringLiteral("record/tcSource")).toString(), &s.tcSource);
    Timecode::rateFromLabel(q.value(QStringLiteral("record/tcRate")).toString(), &s.tcRate);
    s.freeRunStart = q.value(QStringLiteral("record/freeRunStart"), s.freeRunStart).toString();
    s.ltcChannel = q.value(QStringLiteral("record/ltcChannel"), 0).toInt();
    s.mtcPort = q.value(QStringLiteral("record/mtcPort")).toString();
    s.info.show = q.value(QStringLiteral("record/info/show")).toString();
    s.info.venue = q.value(QStringLiteral("record/info/venue")).toString();
    s.info.performance = q.value(QStringLiteral("record/info/performance")).toString();
    s.info.engineer = q.value(QStringLiteral("record/info/engineer")).toString();
    s.info.console = q.value(QStringLiteral("record/info/console")).toString();
    s.info.notes = q.value(QStringLiteral("record/info/notes")).toString();
    s.alsoPerChannelFiles = q.value(QStringLiteral("record/alsoPerChannelFiles"), false).toBool();

    // Names are kept per device, by device channel.
    const QStringList byChannel =
        q.value(QStringLiteral("record/channelNames/") + deviceKey(s.deviceId)).toStringList();
    if (s.channels.isEmpty()) {
        s.channelNames = byChannel;
    } else {
        for (int c : s.channels) s.channelNames << byChannel.value(c - 1);
    }
    return s;
}

void ShowRecorder::saveSettings(const RecorderSettings &s)
{
    auto st = openSettings();
    QSettings &q = *st;
    q.setValue(QStringLiteral("record/deviceId"), QString::fromLatin1(s.deviceId.toBase64()));
    q.setValue(QStringLiteral("record/sampleRate"), s.sampleRate);
    QStringList chans;
    for (int c : s.channels) chans << QString::number(c);
    q.setValue(QStringLiteral("record/channels"), chans.join(QLatin1Char(',')));
    q.setValue(QStringLiteral("record/format"), meta::formatKey(s.format));
    q.setValue(QStringLiteral("record/folder"), s.folder);
    q.setValue(QStringLiteral("record/tcSource"), meta::sourceKey(s.tcSource));
    q.setValue(QStringLiteral("record/tcRate"), Timecode::rateLabel(s.tcRate));
    q.setValue(QStringLiteral("record/freeRunStart"), s.freeRunStart);
    q.setValue(QStringLiteral("record/ltcChannel"), s.ltcChannel);
    q.setValue(QStringLiteral("record/mtcPort"), s.mtcPort);
    q.setValue(QStringLiteral("record/info/show"), s.info.show);
    q.setValue(QStringLiteral("record/info/venue"), s.info.venue);
    q.setValue(QStringLiteral("record/info/performance"), s.info.performance);
    q.setValue(QStringLiteral("record/info/engineer"), s.info.engineer);
    q.setValue(QStringLiteral("record/info/console"), s.info.console);
    q.setValue(QStringLiteral("record/info/notes"), s.info.notes);
    q.setValue(QStringLiteral("record/alsoPerChannelFiles"), s.alsoPerChannelFiles);

    const QString key = QStringLiteral("record/channelNames/") + deviceKey(s.deviceId);
    QStringList byChannel = q.value(key).toStringList();
    for (int i = 0; i < s.channelNames.size(); ++i) {
        const int ch = s.channels.isEmpty() ? i + 1 : s.channels.value(i);
        if (ch < 1 || ch > kMaxChannels) continue;
        while (byChannel.size() < ch) byChannel << QString();
        byChannel[ch - 1] = s.channelNames[i];
    }
    q.setValue(key, byChannel);
    q.sync();
}

QString ShowRecorder::defaultFolder()
{
    const QString f = QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + QStringLiteral("/quewi Recordings");
    QDir().mkpath(f);
    return f;
}

// ── Recovery ─────────────────────────────────────────────────────────────

QStringList ShowRecorder::recoverUnfinished(const QString &folder)
{
    QStringList repaired;
    const QDir dir(folder);
    if (folder.isEmpty() || !dir.exists()) return repaired;
    for (const QFileInfo &fi : dir.entryInfoList({ QStringLiteral("*.quewirec") }, QDir::Files)) {
        QFile jf(fi.absoluteFilePath());
        if (!jf.open(QIODevice::ReadOnly)) continue;
        const QJsonDocument doc = QJsonDocument::fromJson(jf.readAll());
        jf.close();
        TakeMeta t;
        if (!meta::fromJson(doc.object(), &t) || t.finalized) continue;
        // The wav sits next to its sidecar, whatever path the json remembers.
        t.wavPath = dir.filePath(fi.completeBaseName() + QStringLiteral(".wav"));
        if (!QFileInfo::exists(t.wavPath)) continue;

        // Still being recorded (by us or another quewi)? Leave it alone.
        QLockFile lk(meta::sidecarPath(t.wavPath, QStringLiteral("quewirec.lock")));
        lk.setStaleLockTime(0);
        if (!lk.tryLock(0)) continue;

        BwfWriter w;
        if (!w.openExisting(t.wavPath, nullptr)) continue;
        t.frames = w.framesWritten();
        t.dataBytes = w.dataBytes();
        t.recovered = true;
        t.endReason = tr("Recovered: quewi closed before the recording was stopped.");
        t.log << t.endReason;
        QVector<Marker> kept;
        for (const auto &m : t.markers)
            if (m.sample <= t.frames) kept << m;
        t.markers = kept;
        w.patchBext(meta::bext(t));
        t.finalized = w.finalize(meta::cuePoints(t), meta::ixml(t));
        // The per-channel copies (alsoPerChannelFiles) were cut short too.
        for (int i = 0; i < t.channelFiles.size(); ++i) {
            const QString cp = dir.filePath(t.channelFiles[i]);
            if (!QFileInfo::exists(cp)) continue;
            BwfWriter cw;
            if (!cw.openExisting(cp, nullptr)) continue;
            const TakeMeta cm = meta::channelFileMeta(t, i, cp);
            cw.patchBext(meta::bext(cm));
            cw.finalize(meta::cuePoints(t), meta::ixml(cm));
        }
        meta::writeSidecars(t, nullptr);
        lk.unlock();
        if (t.finalized) repaired << t.wavPath;
    }
    return repaired;
}

} // namespace quewi::record
