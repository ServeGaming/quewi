"""End-to-end: the ACTIVE strip's Waveform toggle.

Runs a quewi offscreen (no window) with three audio cues whose files carry a
quiet shaped tone, played at -96 dB so nothing is heard. With the strip in
waveform mode:

  * one playing track shows a waveform (not the bar), 64 px tall;
  * three at once all show waveforms, shrunk to 38 px each;
  * switching back to the bar hides every waveform;
  * a picture of each state is saved next to the script's temp files.

The test leaves the toggle off (the default), since it is a saved preference.

    python tests/e2e/active_waveform.py build/windows-release/quewi.exe
"""
import json, math, os, struct, subprocess, sys, tempfile, time, wave
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import collab_e2e as e

exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/windows-release/quewi.exe")
PORT = 53651
env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QUEWI_OSC_PORT=str(PORT), QUEWI_TEST_HOOKS="1",
           QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"))
env.pop("QUEWI_COLLAB_PORT", None)
tmp = tempfile.mkdtemp(prefix="quewi-wave-")
failed = []


def check(label, ok):
    print(("PASS " if ok else "FAIL ") + label, flush=True)
    if not ok:
        failed.append(label)


def tone(path, seconds, shape):
    """A 220 Hz tone whose loudness follows shape(t in 0..1), peak 0.25."""
    rate = 22050
    frames = bytearray()
    n = int(rate * seconds)
    for i in range(n):
        a = 0.25 * shape(i / n) * math.sin(2 * math.pi * 220 * i / rate)
        s = int(a * 32767)
        frames += struct.pack("<hh", s, s)
    with wave.open(path, "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(rate)
        w.writeframes(bytes(frames))


shapes = [lambda t: 0.2 + 0.8 * abs(math.sin(t * math.pi * 6)),
          lambda t: t,
          lambda t: 1.0 if (int(t * 10) % 2) else 0.3]
files = []
for i, sh in enumerate(shapes):
    f = os.path.join(tmp, f"track{i + 1}.wav")
    tone(f, 20, sh)
    files.append(f)

p = subprocess.Popen([exe, "--selftest-idle"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    r = e.Remote(PORT)
    e.wait_for(lambda: r.ask("/quewi/query/version", "/quewi/reply/version"), "quewi up")
    r.send("/quewi/test/windowSize", 1440, 900)
    for i, f in enumerate(files):
        n = float(i + 1)
        r.send("/quewi/cue/add", "audio", n, f"Track {i + 1}")
        time.sleep(0.3)
        r.send(f"/quewi/cue/{i + 1}/set/gainDb", -96.0)
        r.send(f"/quewi/cue/{i + 1}/set/filePath", f)
    time.sleep(2.0)   # decode

    def rows():
        v = r.ask("/quewi/test/activeRows", "/quewi/test/reply/activeRows")
        return json.loads(v[0]) if v else None

    r.send("/quewi/test/activeWaveform", 1)
    r.send("/quewi/cue/start", 1.0)
    one = e.wait_for(lambda: (lambda s: s if s and len(s["rows"]) == 1 and s["rows"][0]["wave"] else None)(rows()),
                     "one waveform row")
    check(f"one track playing shows a waveform: {one}", one and one["waveformMode"])
    check("…64 px tall", one and one["rows"][0]["waveH"] == 64)
    time.sleep(1.0)
    r.send("/quewi/test/grab", os.path.join(tmp, "one.png"))

    r.send("/quewi/cue/start", 2.0)
    r.send("/quewi/cue/start", 3.0)
    three = e.wait_for(lambda: (lambda s: s if s and len(s["rows"]) == 3 else None)(rows()), "three rows")
    time.sleep(0.5)
    three = rows()
    check(f"three tracks: all waveforms ({three})", three and all(x["wave"] for x in three["rows"]))
    check("…shrunk to 38 px each", three and all(x["waveH"] == 38 for x in three["rows"]))
    r.send("/quewi/test/grab", os.path.join(tmp, "three.png"))

    r.send("/quewi/test/activeWaveform", 0)
    time.sleep(0.5)
    bar = rows()
    check(f"back to the bar: no waveforms ({bar})",
          bar and not bar["waveformMode"] and len(bar["rows"]) == 3 and not any(x["wave"] for x in bar["rows"]))
    r.send("/quewi/test/grab", os.path.join(tmp, "bar.png"))
    time.sleep(0.5)
    r.send("/quewi/panic")
    time.sleep(0.3)
finally:
    p.terminate(); p.wait(10)
print("pictures in", tmp)
print("PASS active waveform" if not failed else f"{len(failed)} failure(s)")
sys.exit(1 if failed else 0)
