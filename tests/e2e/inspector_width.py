"""End-to-end: the Inspector keeps the width you give it, cue after cue.

It used to shrink on every selection: the window's middle claimed the width of
the widest hidden page (soundboard, Matrix List) and the NEXT label grew with
each cue's name. Runs a quewi offscreen in a MacBook-sized window, sets the
Inspector to 560 px, selects cues of every type (two with very long names)
and checks the width never moves.

    python tests/e2e/inspector_width.py build/windows-release/quewi.exe
"""
import os, subprocess, sys, tempfile, time, wave
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import collab_e2e as e

exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/windows-release/quewi.exe")
env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QUEWI_OSC_PORT="53631", QUEWI_TEST_HOOKS="1",
           QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"))
p = subprocess.Popen([exe, "--selftest-idle"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
failed = []
try:
    r = e.Remote(53631)
    e.wait_for(lambda: r.ask("/quewi/query/version", "/quewi/reply/version"), "quewi up")
    d = tempfile.mkdtemp()
    wav = os.path.join(d, "a very long file name for a song that goes on and on and on.wav")
    with wave.open(wav, "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(48000); w.writeframes(b"\0" * 4 * 4800)
    long = " with a really very long name that goes on past the edge of any sensible screen"
    types = [("audio", 1.0), ("memo", 2.0), ("fade", 3.0), ("group", 4.0), ("osc", 5.0),
             ("wait", 6.0), ("midi", 7.0), ("video", 8.0), ("audio", 9.0)]
    for t, n in types:
        r.send("/quewi/cue/add", t, n, f"{t} cue" + (long if n in (2.0, 9.0) else ""))
    time.sleep(1); r.send("/quewi/cue/1/set/filePath", wav)
    r.send("/quewi/test/windowSize", 1440, 900); time.sleep(1)
    width = lambda *a: (r.ask("/quewi/test/inspectorWidth", "/quewi/test/reply/inspectorWidth", *a) or [None])[0]
    width(560); time.sleep(0.5)
    w0 = width()
    print("Inspector set to", w0)
    if w0 is None or abs(w0 - 560) > 4: failed.append(f"couldn't set the Inspector to 560 px (got {w0})")
    for _ in range(2):
        for t, n in types:
            r.send("/quewi/cue/select", n); time.sleep(0.3)
            w = width()
            if w != w0: failed.append(f"selecting cue {n} ({t}) changed the Inspector {w0} -> {w}")
finally:
    p.terminate(); p.wait(10)
for f in failed: print("FAIL", f)
print("PASS the Inspector kept its width through every cue" if not failed else f"{len(failed)} failure(s)")
sys.exit(1 if failed else 0)
