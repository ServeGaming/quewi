#include "record/CaptureSource.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSource>
#include <QIODevice>
#include <QMediaDevices>
#include <QThread>
#include <QTimer>

#include <chrono>
#include <cstring>
#include <vector>

namespace quewi::record {

// ─── Testing hooks ────────────────────────────────────────────────────────

namespace testing {
Hooks &hooks()
{
    static Hooks h;
    return h;
}
std::atomic<int> &writerStallMs()
{
    static std::atomic<int> ms{ 0 };
    return ms;
}
void resetHooks()
{
    hooks() = Hooks{};
    writerStallMs() = 0;
}
} // namespace testing

// ─── The real device: QAudioSource on its own thread ──────────────────────

namespace {

class QtCaptureSource : public CaptureSource {
public:
    ~QtCaptureSource() override { stop(); }

    bool start(const QByteArray &deviceId, int sampleRate, int channels, Sink sink, QString *error) override
    {
        stop();
        m_sink = std::move(sink);
        m_thread.setObjectName(QStringLiteral("quewi-record-capture"));
        m_thread.start(QThread::TimeCriticalPriority);
        m_ctx = new QObject;
        m_ctx->moveToThread(&m_thread);
        bool ok = false;
        QString err;
        QMetaObject::invokeMethod(m_ctx, [&] { ok = openOnThread(deviceId, sampleRate, channels, &err); },
                                  Qt::BlockingQueuedConnection);
        if (!ok) {
            stop();
            if (error) *error = err;
        }
        return ok;
    }

    void stop() override
    {
        if (!m_ctx) return;
        QMetaObject::invokeMethod(m_ctx, [this] { closeOnThread(); }, Qt::BlockingQueuedConnection);
        m_thread.quit();
        m_thread.wait();
        delete m_ctx;
        m_ctx = nullptr;
    }

    QString runtimeError() const override
    {
        std::lock_guard lk(m_errMutex);
        return m_error;
    }

private:
    bool openOnThread(const QByteArray &deviceId, int sampleRate, int channels, QString *err)
    {
        QAudioDevice dev;
        if (deviceId.isEmpty()) {
            dev = QMediaDevices::defaultAudioInput();
        } else {
            for (const auto &d : QMediaDevices::audioInputs())
                if (d.id() == deviceId) { dev = d; break; }
        }
        if (dev.isNull()) {
            *err = QStringLiteral("The input device isn't connected.");
            return false;
        }

        QAudioFormat fmt;
        const QList<int> counts = { channels, qMax(channels, dev.maximumChannelCount()) };
        const QAudioFormat::SampleFormat kinds[] = { QAudioFormat::Float, QAudioFormat::Int32, QAudioFormat::Int16 };
        for (int chs : counts) {
            for (auto sf : kinds) {
                QAudioFormat f;
                f.setSampleRate(sampleRate);
                f.setChannelCount(chs);
                f.setSampleFormat(sf);
                if (dev.isFormatSupported(f)) { fmt = f; break; }
            }
            if (fmt.isValid()) break;
        }
        if (!fmt.isValid()) {
            // Nothing claimed support; try anyway (some backends under-report).
            fmt.setSampleRate(sampleRate);
            fmt.setChannelCount(channels);
            fmt.setSampleFormat(QAudioFormat::Float);
        }
        m_fmt = fmt;
        m_src = new QAudioSource(dev, fmt, m_ctx);
        m_src->setBufferSize(fmt.bytesForDuration(500'000));
        m_io = m_src->start();
        if (!m_io || m_src->error() != QtAudio::NoError) {
            *err = QStringLiteral("Couldn't open “%1” at %2 Hz with %3 channels.")
                       .arg(dev.description()).arg(sampleRate).arg(fmt.channelCount());
            delete m_src;
            m_src = nullptr;
            m_io = nullptr;
            return false;
        }
        QObject::connect(m_io, &QIODevice::readyRead, m_ctx, [this] { drain(); });
        QObject::connect(m_src, &QAudioSource::stateChanged, m_ctx, [this](QtAudio::State s) {
            if (s == QtAudio::StoppedState && m_src && m_src->error() != QtAudio::NoError) {
                std::lock_guard lk(m_errMutex);
                m_error = QStringLiteral("The input device stopped (was it unplugged?).");
            }
        });
        m_poll = new QTimer(m_ctx);
        m_poll->setInterval(10);
        QObject::connect(m_poll, &QTimer::timeout, m_ctx, [this] { drain(); });
        m_poll->start();
        return true;
    }

    void closeOnThread()
    {
        if (m_poll) { m_poll->stop(); delete m_poll; m_poll = nullptr; }
        if (m_src) {
            m_src->stop();
            delete m_src;
            m_src = nullptr;
        }
        m_io = nullptr;
        m_pending.clear();
    }

    void drain()
    {
        if (!m_io) return;
        const QByteArray b = m_io->readAll();
        if (b.isEmpty()) return;
        m_pending += b;
        const int chs = m_fmt.channelCount();
        const int bps = m_fmt.bytesPerSample();
        const int bpf = chs * bps;
        if (bpf <= 0) return;
        const qint64 frames = m_pending.size() / bpf;
        if (frames <= 0) return;
        const qint64 n = frames * chs;
        m_conv.resize(size_t(n));
        const char *p = m_pending.constData();
        switch (m_fmt.sampleFormat()) {
        case QAudioFormat::Float:
            std::memcpy(m_conv.data(), p, size_t(n) * sizeof(float));
            break;
        case QAudioFormat::Int32:
            for (qint64 i = 0; i < n; ++i) {
                qint32 v;
                std::memcpy(&v, p + i * 4, 4);
                m_conv[size_t(i)] = float(double(v) / 2147483648.0);
            }
            break;
        case QAudioFormat::Int16:
            for (qint64 i = 0; i < n; ++i) {
                qint16 v;
                std::memcpy(&v, p + i * 2, 2);
                m_conv[size_t(i)] = float(v) / 32768.f;
            }
            break;
        case QAudioFormat::UInt8:
            for (qint64 i = 0; i < n; ++i)
                m_conv[size_t(i)] = (float(quint8(p[i])) - 128.f) / 128.f;
            break;
        default:
            std::fill(m_conv.begin(), m_conv.end(), 0.f);
            break;
        }
        m_pending.remove(0, frames * bpf);
        if (m_sink) m_sink(m_conv.data(), frames, chs);
    }

    QThread m_thread;
    QObject *m_ctx = nullptr;
    QAudioSource *m_src = nullptr;
    QIODevice *m_io = nullptr;
    QTimer *m_poll = nullptr;
    QAudioFormat m_fmt;
    QByteArray m_pending;
    std::vector<float> m_conv;
    Sink m_sink;
    mutable std::mutex m_errMutex;
    QString m_error;
};

} // namespace

std::unique_ptr<CaptureSource> makeQtCaptureSource() { return std::make_unique<QtCaptureSource>(); }

// ─── Fake ─────────────────────────────────────────────────────────────────

FakeCaptureSource::FakeCaptureSource(int channels, Generator gen, int blockFrames, bool realTime)
    : m_channels(channels), m_gen(std::move(gen)), m_block(qMax(1, blockFrames)), m_realTime(realTime)
{
}

FakeCaptureSource::~FakeCaptureSource() { stop(); }

bool FakeCaptureSource::start(const QByteArray &, int sampleRate, int channels, Sink sink, QString *error)
{
    stop();
    if (channels > m_channels) {
        if (error) *error = QStringLiteral("The fake device has only %1 channels.").arg(m_channels);
        return false;
    }
    m_run = true;
    const int chs = m_channels;
    const int block = m_block;
    const bool rt = m_realTime;
    Generator gen = m_gen;
    m_thread = std::thread([this, sampleRate, chs, block, rt, gen, sink] {
        std::vector<float> buf(size_t(block) * size_t(chs));
        qint64 pos = 0;
        const auto t0 = std::chrono::steady_clock::now();
        while (m_run.load()) {
            if (const int s = m_stallMs.exchange(0); s > 0) {
                // A device gap: nothing arrives for `s` ms and those frames are gone.
                std::this_thread::sleep_for(std::chrono::milliseconds(s));
                pos += qint64(s) * sampleRate / 1000;
            }
            if (gen) gen(buf.data(), pos, block, chs);
            else std::fill(buf.begin(), buf.end(), 0.f);
            if (sink) sink(buf.data(), block, chs);
            pos += block;
            if (rt) {
                std::this_thread::sleep_until(t0 + std::chrono::nanoseconds(pos * 1'000'000'000LL / sampleRate));
            } else {
                std::this_thread::yield();
            }
        }
    });
    return true;
}

void FakeCaptureSource::stop()
{
    m_run = false;
    if (m_thread.joinable()) m_thread.join();
}

QString FakeCaptureSource::runtimeError() const
{
    std::lock_guard lk(m_errMutex);
    return m_error;
}

void FakeCaptureSource::failNow(const QString &why)
{
    std::lock_guard lk(m_errMutex);
    m_error = why;
}

} // namespace quewi::record
