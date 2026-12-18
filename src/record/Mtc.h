#pragma once

// MIDI Time Code: the quarter-frame (0xF1) assembler and the full-frame
// sysex (F0 7F <dev> 01 01 hh mm ss ff F7) parser, plus MtcInput — a MIDI
// input of its own (RtMidi with timing + sysex let through; quewi's shared
// MidiInputEngine ignores both).

#include "record/Timecode.h"

#include <QString>
#include <QStringList>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

class RtMidiIn;

namespace quewi::record {

struct MtcTime {
    int hours = 0, minutes = 0, seconds = 0, frames = 0;
    int rateCode = 3;           // 0 = 24, 1 = 25, 2 = 29.97 DF, 3 = 30
    bool quarterFrame = false;  // assembled from quarter frames (the time
                                // of piece 0 — the current frame is +2)
};

class MtcDecoder {
public:
    // One complete MIDI message. Returns a time when it completes one.
    std::optional<MtcTime> feed(const unsigned char *msg, size_t n);
    void reset();

    static Timecode::Rate rateFromCode(int code);
    // The frame count now: full frames as they are, quarter frames +2.
    static bool currentFrames(const MtcTime &t, Timecode::Rate rate, qint64 *frames);

private:
    int m_nibbles[8] = {};
    int m_mask = 0;
    int m_last = -1;
};

// A MIDI input port that decodes MTC. Callback on RtMidi's thread; the reads
// are thread-safe.
class MtcInput {
public:
    MtcInput();
    ~MtcInput();
    static QStringList ports();
    bool open(const QString &portName, QString *error);
    void close();
    bool isOpen() const;

    // Feed a message as if it came from the port (tests). `atNs` = steady clock.
    void feedForTesting(const unsigned char *msg, size_t n, qint64 atNs);

    // The last time received and when (steady-clock ns). false = none yet.
    bool latest(MtcTime *t, qint64 *atNs) const;
    bool locked(qint64 nowNs, qint64 windowNs = 500'000'000) const;

private:
    static void callback(double, std::vector<unsigned char> *msg, void *self);
    void handle(const unsigned char *msg, size_t n, qint64 atNs);

    std::unique_ptr<RtMidiIn> m_in;
    mutable std::mutex m_mutex;
    MtcDecoder m_decoder;
    MtcTime m_last;
    qint64 m_lastNs = 0;
    bool m_have = false;
};

qint64 steadyNowNs();

} // namespace quewi::record
