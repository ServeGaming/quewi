#include "record/Ltc.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace quewi::record {

namespace {
constexpr quint8 kSync[16] = { 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1 };

int bitsValue(const std::array<quint8, 80> &b, int first, int count)
{
    int v = 0;
    for (int i = 0; i < count; ++i)
        v |= int(b[size_t(first + i)] & 1) << i;
    return v;
}

void setBits(std::array<quint8, 80> &b, int first, int count, int value)
{
    for (int i = 0; i < count; ++i)
        b[size_t(first + i)] = quint8((value >> i) & 1);
}
} // namespace

Timecode::Rate ltcCarrierRate(Timecode::Rate r)
{
    switch (r) {
    case Timecode::Rate::Fps50:      return Timecode::Rate::Fps25;
    case Timecode::Rate::Fps59_94:   return Timecode::Rate::Fps29_97;
    case Timecode::Rate::Fps59_94DF: return Timecode::Rate::Fps29_97DF;
    case Timecode::Rate::Fps60:      return Timecode::Rate::Fps30;
    default:                         return r;
    }
}

bool ltcFrameCount(const LtcFrame &f, Timecode::Rate r, qint64 *frames)
{
    const int mul = ltcCarrierRate(r) == r ? 1 : 2;
    return Timecode::fromParts(f.hours, f.minutes, f.seconds, f.frames * mul, r, frames);
}

// ─── Decoder ──────────────────────────────────────────────────────────────

LtcDecoder::LtcDecoder(int sampleRate)
    : m_rate(sampleRate > 0 ? sampleRate : 48000)
{
    m_minPeriod = double(m_rate) / (60.0 * 80.0);
    m_maxPeriod = double(m_rate) / (24000.0 / 1001.0 * 80.0);
    reset();
}

void LtcDecoder::reset()
{
    m_pos = 0;
    m_prev = 0.f;
    m_env = 0.f;
    m_state = 0;
    m_lastCrossing = -1;
    m_lastTransition = -1;
    m_bitPeriod = double(m_rate) / (25.0 * 80.0);
    m_halfPending = false;
    m_bitCount = 0;
}

void LtcDecoder::feed(const float *samples, qint64 n, qint64 stride, std::vector<LtcFrame> &out)
{
    if (!samples || n <= 0) return;
    if (stride < 1) stride = 1;
    // Envelope decays over ~0.2 s, so the threshold follows the level.
    const float decay = 1.f - 1.f / (0.2f * float(m_rate));
    for (qint64 i = 0; i < n; ++i) {
        const float x = samples[i * stride];
        const float ax = std::fabs(x);
        m_env = std::max(ax, m_env * decay);
        const float thr = std::max(0.1f * m_env, 0.002f);
        const double g = double(m_pos + i);
        if ((m_prev < 0.f) != (x < 0.f) && m_prev != x)
            m_lastCrossing = (g - 1.0) + double(m_prev) / double(m_prev - x);
        if (x < -thr && m_state >= 0) {
            if (m_state > 0) onTransition(m_lastCrossing >= 0 ? m_lastCrossing : g, out);
            m_state = -1;
        } else if (x > thr && m_state <= 0) {
            if (m_state < 0) onTransition(m_lastCrossing >= 0 ? m_lastCrossing : g, out);
            m_state = 1;
        }
        m_prev = x;
    }
    m_pos += n;
}

void LtcDecoder::onTransition(double t, std::vector<LtcFrame> &out)
{
    if (m_lastTransition < 0) { m_lastTransition = t; return; }
    const double iv = t - m_lastTransition;
    const double prevT = m_lastTransition;
    m_lastTransition = t;
    if (iv <= 0) return;
    if (iv > 2.5 * m_maxPeriod) {      // silence / dropout: start over
        m_halfPending = false;
        m_bitCount = 0;
        return;
    }
    const double lo = m_minPeriod * 0.7, hi = m_maxPeriod * 1.3;
    double T = m_bitPeriod;
    bool full;
    if (iv > 1.45 * T) {               // way longer than we thought: re-seed
        T = std::clamp(iv, lo, hi);
        full = true;
    } else if (iv < 0.3 * T) {         // way shorter: those are half bits
        T = std::clamp(iv * 2.0, lo, hi);
        full = false;
    } else {
        full = iv >= 0.75 * T;
    }
    if (full) {
        if (m_halfPending) {           // a lone half: lost alignment, resync
            m_halfPending = false;
            m_bitCount = 0;
        }
        T = 0.8 * T + 0.2 * iv;
        m_bitPeriod = std::clamp(T, lo, hi);
        pushBit(0, prevT, t, out);
    } else {
        T = 0.8 * T + 0.2 * (2.0 * iv);
        m_bitPeriod = std::clamp(T, lo, hi);
        if (!m_halfPending) {
            m_halfPending = true;
            m_halfStart = prevT;
        } else {
            m_halfPending = false;
            pushBit(1, m_halfStart, t, out);
        }
    }
}

void LtcDecoder::pushBit(int bit, double start, double end, std::vector<LtcFrame> &out)
{
    if (m_bitCount < 80) {
        m_bits[size_t(m_bitCount)] = quint8(bit);
        m_bitStart[size_t(m_bitCount)] = start;
        ++m_bitCount;
    } else {
        std::memmove(m_bits.data(), m_bits.data() + 1, 79);
        std::memmove(m_bitStart.data(), m_bitStart.data() + 1, 79 * sizeof(double));
        m_bits[79] = quint8(bit);
        m_bitStart[79] = start;
    }
    if (m_bitCount < 80) return;
    for (int i = 0; i < 16; ++i)
        if (m_bits[size_t(64 + i)] != kSync[i]) return;

    LtcFrame f;
    f.frames  = bitsValue(m_bits, 0, 4) + 10 * bitsValue(m_bits, 8, 2);
    f.dropFrame = m_bits[10] != 0;
    f.seconds = bitsValue(m_bits, 16, 4) + 10 * bitsValue(m_bits, 24, 3);
    f.minutes = bitsValue(m_bits, 32, 4) + 10 * bitsValue(m_bits, 40, 3);
    f.hours   = bitsValue(m_bits, 48, 4) + 10 * bitsValue(m_bits, 56, 2);
    quint32 ub = 0;
    for (int g = 0; g < 8; ++g)
        ub |= quint32(bitsValue(m_bits, 4 + 8 * g, 4)) << (4 * g);
    f.userBits = ub;
    f.startSample = m_bitStart[0];
    f.endSample = end;
    if (f.frames < 60 && f.seconds < 60 && f.minutes < 60 && f.hours < 24)
        out.push_back(f);
    m_bitCount = 0;
}

// ─── Encoder ──────────────────────────────────────────────────────────────

LtcEncoder::LtcEncoder(int sampleRate, Timecode::Rate rate, float amplitude)
    : m_rate(sampleRate > 0 ? sampleRate : 48000), m_tcRate(ltcCarrierRate(rate)), m_amp(amplitude)
{
    m_bitPeriod = double(m_rate) / (Timecode::fps(m_tcRate) * 80.0);
    m_hfr = m_tcRate != rate ? rate : m_tcRate;
}

void LtcEncoder::setFrame(qint64 frameCount)
{
    if (m_hfr != m_tcRate) {
        int h = 0, m = 0, s = 0, f = 0;
        Timecode::toParts(frameCount, m_hfr, &h, &m, &s, &f);
        Timecode::fromParts(h, m, s, f / 2, m_tcRate, &frameCount);
    }
    m_frame = frameCount;
    m_started = false;
    m_bit = 0;
    m_t = 0;
}

std::array<quint8, 80> LtcEncoder::frameBits(qint64 frameCount, Timecode::Rate rate, quint32 userBits)
{
    // `rate` here is what's on the wire: callers pass the carrier rate.
    std::array<quint8, 80> b{};
    int h = 0, m = 0, s = 0, f = 0;
    Timecode::toParts(frameCount, rate, &h, &m, &s, &f);
    setBits(b, 0, 4, f % 10);
    setBits(b, 8, 2, f / 10);
    b[10] = Timecode::isDropFrame(rate) ? 1 : 0;
    setBits(b, 16, 4, s % 10);
    setBits(b, 24, 3, s / 10);
    setBits(b, 32, 4, m % 10);
    setBits(b, 40, 3, m / 10);
    setBits(b, 48, 4, h % 10);
    setBits(b, 56, 2, h / 10);
    for (int g = 0; g < 8; ++g)
        setBits(b, 4 + 8 * g, 4, int((userBits >> (4 * g)) & 0xF));
    for (int i = 0; i < 16; ++i)
        b[size_t(64 + i)] = kSync[i];
    // Polarity correction bit: make the count of zeros even.
    const int pc = (Timecode::nominalFps(rate) == 25 || Timecode::nominalFps(rate) == 50) ? 59 : 27;
    int zeros = 0;
    for (int i = 0; i < 80; ++i)
        if (i != pc && b[size_t(i)] == 0) ++zeros;
    // Odd so far: a 0 here evens it out; even so far: a 1 keeps it even.
    b[size_t(pc)] = (zeros % 2 == 1) ? 0 : 1;
    return b;
}

void LtcEncoder::loadFrame()
{
    const qint64 day = Timecode::framesPerDay(m_tcRate);
    m_frame %= day;
    if (m_frame < 0) m_frame += day;
    m_bits = frameBits(m_frame, m_tcRate, m_userBits);
}

void LtcEncoder::generate(float *out, qint64 n, qint64 stride)
{
    if (stride < 1) stride = 1;
    for (qint64 i = 0; i < n; ++i) {
        if (!m_started) {
            loadFrame();
            m_started = true;
            m_bit = 0;
            m_t = 0;
            m_halfDone = false;
            m_level = -m_level;      // the transition that opens bit 0
        }
        out[i * stride] = m_level * m_amp;
        m_t += 1.0;
        if (!m_halfDone && m_bits[size_t(m_bit)] && m_t >= m_bitPeriod * 0.5) {
            m_level = -m_level;
            m_halfDone = true;
        }
        if (m_t >= m_bitPeriod) {
            m_t -= m_bitPeriod;
            if (++m_bit == 80) {
                m_bit = 0;
                ++m_frame;
                loadFrame();
            }
            m_level = -m_level;
            m_halfDone = false;
        }
    }
}

} // namespace quewi::record
