"""Pictures of the Inspector, cue type by cue type, in either design.

Runs a quewi offscreen, builds a small show (audio, fade, group, start, video,
memo, an audio cue with a very long name and a missing file, ...), floats the
Inspector at each width and saves a PNG per cue:

    <out>/<design>_<width>_<nn>_<type>.png

    python tests/e2e/inspector_render.py build/windows-release/quewi.exe out_dir [classic] [new] [360 560 ...]

Defaults: both designs, 360 and 560 px. For looking at, not a pass/fail test.
"""
import math, os, struct, subprocess, sys, tempfile, time, wave
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import collab_e2e as e
exe = os.path.abspath(sys.argv[1]); out = os.path.abspath(sys.argv[2])
os.makedirs(out, exist_ok=True)
designs = [a for a in sys.argv[3:] if not a.isdigit()] or ["classic", "new"]
WIDTHS = [int(a) for a in sys.argv[3:] if a.isdigit()] or [360, 560]
PORT = 53673
env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QUEWI_OSC_PORT=str(PORT), QUEWI_TEST_HOOKS="1",
           QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"))
p = subprocess.Popen([exe, "--selftest-idle"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
LONG = "01 - Overture (Full Orchestra, Final Mix, Revised for the Tuesday Matinee, Do Not Use the Old One) v12 FINAL"
try:
    r = e.Remote(PORT)
    e.wait_for(lambda: r.ask("/quewi/query/version", "/quewi/reply/version"), "up")
    d = os.path.join(tempfile.gettempdir(), "quewi-inspector-render"); os.makedirs(d, exist_ok=True)
    wav = os.path.join(d, "Act 1 - Overture (final mix).wav")
    fr = bytearray()
    for i in range(22050 * 8):
        a = 0.5 * (0.2 + 0.8 * abs(math.sin(i / 22050 * 1.3))) * math.sin(2 * math.pi * 220 * i / 22050)
        v = int(a * 32767); fr += struct.pack("<hh", v, v)
    with wave.open(wav, "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(22050); w.writeframes(bytes(fr))
    cues = [("audio", 1, "Act 1 - Overture"), ("fade", 2, "Fade out Overture"), ("group", 3, "Storm sequence"),
            ("start", 4, "Start thunder loop"), ("video", 5, "Backdrop - forest at night"), ("memo", 6, "Standby LX 14 and fly cue 3"),
            ("audio", 7, LONG), ("stop", 8, "Stop " + LONG), ("midi", 9, "Desk scene 4"), ("text", 10, "Surtitle"),
            ("light", 11, "House to half"), ("osc", 12, "Eos cue 3.5"), ("wait", 13, "Hold for applause")]
    for t, n, name in cues:
        r.send("/quewi/cue/add", t, float(n), name); time.sleep(0.08)
    time.sleep(0.8)
    ids = {int(c["number"]): c["id"] for c in (r.cues() or [])}
    put = lambda n, f, v: (r.send(f"/quewi/cue/{n}/set/{f}", v), time.sleep(0.06))
    put(1, "filePath", wav); put(1, "gainDb", -6.5); put(1, "preWait", 1.5); put(1, "fadeInSeconds", 2.0)
    put(7, "filePath", os.path.join(d, "missing folder", LONG + ".wav"))
    put(2, "targetId", ids[1]); put(4, "targetId", ids[7]); put(8, "targetId", ids[7])
    put(3, "childIds", ids[1]); put(5, "filePath", os.path.join(d, "Backdrop - forest at night (4k, graded).mp4"))
    put(6, "notes", "Wait for the SM's call. If the flyman is late, hold on the blackout and skip to cue 9.")
    put(10, "text", "The storm breaks over the harbour"); put(12, "address", "/eos/cue/3.5/fire")
    time.sleep(2)
    r.send("/quewi/test/windowSize", 1440, 900); time.sleep(0.6)
    r.send("/quewi/test/inspectorFloat", 1); time.sleep(0.6)
    for design in designs:
        if design != "classic" or len(designs) > 1:   # (an older build has no such hook)
            r.ask("/quewi/test/inspectorDesign", "/quewi/test/reply/inspectorDesign", design); time.sleep(0.6)
        for width in WIDTHS:
            r.send("/quewi/test/inspectorFloatSize", width, 1000); time.sleep(0.5)
            for t, n, name in cues:
                r.send("/quewi/cue/select", float(n)); time.sleep(0.45)
                r.send("/quewi/test/grabInspector", os.path.join(out, f"{design}_{width}_{n:02d}_{t}.png")); time.sleep(0.2)
finally:
    p.terminate(); p.wait(10)
print("pictures in", out)
