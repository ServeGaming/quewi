#pragma once

// quewi's own reader for uncompressed WAV: RIFF / RF64 / BW64 WAVE (BWF too),
// PCM 8/16/24/32-bit and IEEE float 32/64, plain or WAVE_FORMAT_EXTENSIBLE.
//
// Why it exists: AudioFile used to hand every file to QAudioDecoder. Qt's
// FFmpeg plugin crashes (rather than reporting an error) on WAVs FFmpeg
// doesn't recognise — e.g. Show Recorder takes written by quewi 1.4.0, whose
// EXTENSIBLE fmt chunk carried a mangled sub-format GUID. PCM/float WAV is
// trivial to read ourselves, so we do, and only compressed WAVs (ADPCM,
// MP3-in-WAV, A-law…) still go to the media decoder.
//
// Tolerant where it's safe to be: the EXTENSIBLE sub-format is taken from the
// GUID's first two bytes whatever its tail looks like, extra bytes after the
// fmt structure are ignored, odd chunks are padded, the data chunk needn't be
// last, and a file cut short plays what's there.

#include <QByteArray>
#include <QString>
#include <QtGlobal>

class QIODevice;

namespace quewi::audio::wav {

enum class Probe {
    NotWav,        // no RIFF/RF64/BW64 + WAVE header: not ours to judge
    Native,        // PCM / float this reader decodes
    Compressed,    // a well-formed WAV in a codec we don't decode: ask QAudioDecoder
    Malformed,     // a WAV we can't make sense of: don't hand it to anything
};

enum class SampleType { U8, S16, S24, S32, F32, F64 };

struct Layout {
    Probe   probe = Probe::NotWav;
    QString error;                  // why, for Malformed (plain English)

    bool    rf64 = false;           // RF64 / BW64 container
    quint16 formatTag = 0;          // as written (0xFFFE = extensible)
    quint16 subFormat = 0;          // effective codec: 1 PCM, 3 float, …
    bool    extensible = false;
    bool    standardGuid = true;    // extensible: GUID tail is KSDATAFORMAT's
    int     channels = 0;
    int     sampleRate = 0;
    int     bitsPerSample = 0;      // wBitsPerSample as written
    int     blockAlign = 0;
    SampleType sample = SampleType::S16;
    int     bytesPerSample = 0;     // container size: blockAlign / channels

    qint64  fmtChunkOffset = -1;    // chunk header
    quint32 fmtChunkSize = 0;
    qint64  dataOffset = -1;        // payload
    qint64  dataBytes = 0;          // usable: whole frames present in the file
    qint64  frames = 0;
    bool    truncated = false;      // the header promised more than the file has
    qint64  fileSize = 0;
};

// Cheap header-only look (a few small reads).
Layout probe(const QString &path);
Layout probe(QIODevice &dev);

// True for a RIFF/RF64/BW64 + WAVE header (the first 12 bytes).
bool sniff(const QByteArray &first12);

// Convert `frames` frames of raw data (as laid out in `l`) to interleaved float.
void toFloat(const char *src, qint64 frames, const Layout &l, float *dst);

// The KSDATAFORMAT_SUBTYPE_* GUID tail after the 4-byte format tag.
QByteArray standardGuidTail();   // 12 bytes: 00 00 10 00 80 00 00 aa 00 38 9b 71

} // namespace quewi::audio::wav
