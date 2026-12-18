#pragma once

// SMPTE LTC (linear timecode) — biphase-mark decode from audio samples, and
// a small encoder (used by the tests and the fake capture source).
//
// An LTC frame is 80 bits, sent bit 0 first; each bit cell starts with a
// transition and a "1" has a second one in the middle. Bits 64–79 are the
// sync word 0011 1111 1111 1101. See SMPTE 12M.

#include "record/Timecode.h"

#include <QtGlobal>

#include <array>
#include <vector>

namespace quewi::record {

struct LtcFrame {
    int  hours = 0, minutes = 0, seconds = 0, frames = 0;
    bool dropFrame = false;     // bit 10
    quint32 userBits = 0;       // the 8 user-bit nibbles, group 1 in the low nibble
    double startSample = 0;     // stream position (samples fed) where bit 0 began
    double endSample = 0;       // … where the frame's last bit ended
};

// LTC has two bits for the frame tens, so 50 / 59.94 / 60 fps timecode is
// carried at half rate (25 / 29.97 / 30) with frame pairs (SMPTE 12-1).
Timecode::Rate ltcCarrierRate(Timecode::Rate r);
// A decoded frame → frame count at `r` (doubling the frames for 50/60).
bool ltcFrameCount(const LtcFrame &f, Timecode::Rate r, qint64 *frames);

class LtcDecoder {
public:
    explicit LtcDecoder(int sampleRate = 48000);
    void reset();
    int sampleRate() const { return m_rate; }

    // Feed `n` mono samples (`stride` floats apart — an interleaved buffer's
    // channel). Every frame completed in them is appended to `out`.
    void feed(const float *samples, qint64 n, qint64 stride, std::vector<LtcFrame> &out);
    qint64 samplesFed() const { return m_pos; }

private:
    void onTransition(double t, std::vector<LtcFrame> &out);
    void pushBit(int bit, double start, double end, std::vector<LtcFrame> &out);

    int    m_rate;
    qint64 m_pos = 0;           // samples fed so far
    float  m_prev = 0.f;
    float  m_env = 0.f;
    int    m_state = 0;         // +1 / -1 / 0 (unknown)
    double m_lastCrossing = -1;
    double m_lastTransition = -1;
    double m_bitPeriod;         // samples per bit, tracked
    double m_minPeriod, m_maxPeriod;
    bool   m_halfPending = false;
    double m_halfStart = 0;
    double m_bitStartForNext = -1;
    std::array<quint8, 80> m_bits{};
    std::array<double, 80> m_bitStart{};
    int    m_bitCount = 0;      // bits in the window (≤ 80)
};

class LtcEncoder {
public:
    LtcEncoder(int sampleRate, Timecode::Rate rate, float amplitude = 0.5f);
    void setFrame(qint64 frameCount);       // the next frame to send (at the rate given)
    qint64 frame() const { return m_frame; }
    void setUserBits(quint32 ub) { m_userBits = ub; }
    // Streams the signal: `n` samples into out[0], out[stride], …
    void generate(float *out, qint64 n, qint64 stride = 1);
    // Bits of one frame (bit 0 first), for tests.
    static std::array<quint8, 80> frameBits(qint64 frameCount, Timecode::Rate rate, quint32 userBits = 0);

private:
    void loadFrame();

    int m_rate;
    Timecode::Rate m_tcRate;                // the carrier rate (see ltcCarrierRate)
    Timecode::Rate m_hfr = Timecode::Rate::Fps30;   // the rate setFrame() counts in
    float m_amp;
    double m_bitPeriod;
    qint64 m_frame = 0;
    quint32 m_userBits = 0;
    std::array<quint8, 80> m_bits{};
    int m_bit = 0;
    double m_t = 0;
    float m_level = 1.f;
    bool m_halfDone = false;
    bool m_started = false;
};

} // namespace quewi::record
