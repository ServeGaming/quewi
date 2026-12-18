#include "record/Mtc.h"

#include <RtMidi.h>

#include <chrono>
#include <vector>

namespace quewi::record {

qint64 steadyNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ─── Decoder ──────────────────────────────────────────────────────────────

void MtcDecoder::reset()
{
    m_mask = 0;
    m_last = -1;
}

std::optional<MtcTime> MtcDecoder::feed(const unsigned char *msg, size_t n)
{
    if (!msg || n == 0) return std::nullopt;
    if (msg[0] == 0xF1 && n >= 2) {
        const int piece = (msg[1] >> 4) & 7;
        const int value = msg[1] & 0x0F;
        if (piece == 0) {
            m_mask = 1;
        } else if (piece == m_last + 1 && (m_mask & (1 << (piece - 1)))) {
            m_mask |= 1 << piece;
        } else {
            m_mask = 0;                 // out of order (or running backwards)
        }
        m_last = piece;
        m_nibbles[piece] = value;
        if (piece == 7 && m_mask == 0xFF) {
            MtcTime t;
            t.frames  = m_nibbles[0] | ((m_nibbles[1] & 0x1) << 4);
            t.seconds = m_nibbles[2] | ((m_nibbles[3] & 0x3) << 4);
            t.minutes = m_nibbles[4] | ((m_nibbles[5] & 0x3) << 4);
            t.hours   = m_nibbles[6] | ((m_nibbles[7] & 0x1) << 4);
            t.rateCode = (m_nibbles[7] >> 1) & 0x3;
            t.quarterFrame = true;
            m_mask = 0;
            return t;
        }
        return std::nullopt;
    }
    // Full frame: F0 7F <device> 01 01 hr mn sc fr F7
    if (msg[0] == 0xF0 && n >= 10 && msg[1] == 0x7F && msg[3] == 0x01 && msg[4] == 0x01) {
        MtcTime t;
        t.hours   = msg[5] & 0x1F;
        t.rateCode = (msg[5] >> 5) & 0x3;
        t.minutes = msg[6] & 0x3F;
        t.seconds = msg[7] & 0x3F;
        t.frames  = msg[8] & 0x1F;
        t.quarterFrame = false;
        m_mask = 0;
        m_last = -1;
        return t;
    }
    return std::nullopt;
}

Timecode::Rate MtcDecoder::rateFromCode(int code)
{
    switch (code & 3) {
    case 0: return Timecode::Rate::Fps24;
    case 1: return Timecode::Rate::Fps25;
    case 2: return Timecode::Rate::Fps29_97DF;
    default: return Timecode::Rate::Fps30;
    }
}

bool MtcDecoder::currentFrames(const MtcTime &t, Timecode::Rate rate, qint64 *frames)
{
    qint64 f = 0;
    if (!Timecode::fromParts(t.hours, t.minutes, t.seconds, t.frames, rate, &f))
        return false;
    if (t.quarterFrame) f += 2;
    if (frames) *frames = f % Timecode::framesPerDay(rate);
    return true;
}

// ─── Input ────────────────────────────────────────────────────────────────

MtcInput::MtcInput() = default;
MtcInput::~MtcInput() { close(); }

QStringList MtcInput::ports()
{
    QStringList out;
    try {
        RtMidiIn probe(RtMidi::UNSPECIFIED, "quewi recorder");
        const unsigned n = probe.getPortCount();
        for (unsigned i = 0; i < n; ++i)
            out << QString::fromStdString(probe.getPortName(i));
    } catch (...) {
    }
    return out;
}

bool MtcInput::open(const QString &portName, QString *error)
{
    close();
    try {
        auto in = std::make_unique<RtMidiIn>(RtMidi::UNSPECIFIED, "quewi recorder");
        const unsigned n = in->getPortCount();
        int found = -1;
        for (unsigned i = 0; i < n && found < 0; ++i)
            if (QString::fromStdString(in->getPortName(i)) == portName) found = int(i);
        for (unsigned i = 0; i < n && found < 0; ++i)
            if (QString::fromStdString(in->getPortName(i)).contains(portName, Qt::CaseInsensitive))
                found = int(i);
        if (found < 0) {
            if (error) *error = QStringLiteral("MIDI input “%1” isn't connected.").arg(portName);
            return false;
        }
        in->setCallback(&MtcInput::callback, this);
        in->ignoreTypes(false /*sysex*/, false /*timing*/, true /*active sense*/);
        in->openPort(unsigned(found), "quewi MTC");
        m_in = std::move(in);
    } catch (const std::exception &e) {
        if (error) *error = QString::fromLocal8Bit(e.what());
        return false;
    }
    std::lock_guard lk(m_mutex);
    m_decoder.reset();
    m_have = false;
    return true;
}

void MtcInput::close()
{
    if (m_in) {
        try {
            m_in->cancelCallback();
            m_in->closePort();
        } catch (...) {
        }
        m_in.reset();
    }
}

bool MtcInput::isOpen() const { return m_in != nullptr; }

void MtcInput::callback(double, std::vector<unsigned char> *msg, void *self)
{
    if (!msg || msg->empty() || !self) return;
    static_cast<MtcInput *>(self)->handle(msg->data(), msg->size(), steadyNowNs());
}

void MtcInput::feedForTesting(const unsigned char *msg, size_t n, qint64 atNs)
{
    handle(msg, n, atNs);
}

void MtcInput::handle(const unsigned char *msg, size_t n, qint64 atNs)
{
    std::lock_guard lk(m_mutex);
    if (auto t = m_decoder.feed(msg, n)) {
        m_last = *t;
        m_lastNs = atNs;
        m_have = true;
    }
}

bool MtcInput::latest(MtcTime *t, qint64 *atNs) const
{
    std::lock_guard lk(m_mutex);
    if (!m_have) return false;
    if (t) *t = m_last;
    if (atNs) *atNs = m_lastNs;
    return true;
}

bool MtcInput::locked(qint64 nowNs, qint64 windowNs) const
{
    std::lock_guard lk(m_mutex);
    return m_have && nowNs - m_lastNs <= windowNs;
}

} // namespace quewi::record
