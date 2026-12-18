"""End-to-end: long cue names, file names and paths never break the Inspector.

Mid-show, with long cue names, the Inspector's right-hand side went off the
edge of the panel (it has no sideways scrolling) and the only way to reach the
controls was to pop the panel out and stretch it. This runs a quewi offscreen
in MacBook-sized windows (1280x800, 1440x900), fills a show with cues of every
type that names another cue, a file or a port - all with very long names, some
pointing at files that aren't there - and for every cue, at several Inspector
widths, docked and floating, in both Inspector designs, checks:

  * the Inspector keeps the width it was given,
  * nothing in it sticks out past its right edge,
  * its contents are exactly as wide as the panel, and no field in it is
    squeezed too small to use,
  * the window's own minimum width never grows.

    python tests/e2e/inspector_long_names.py build/windows-release/quewi.exe [--verbose]
"""
import json, os, subprocess, sys, tempfile, time, wave
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import collab_e2e as e

args = [a for a in sys.argv[1:] if not a.startswith("--")]
verbose = "--verbose" in sys.argv
short = "--short" in sys.argv     # the same show with short names, to compare
exe = os.path.abspath(args[0] if args else "build/windows-release/quewi.exe")
PORT = 53671
env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QUEWI_OSC_PORT=str(PORT), QUEWI_TEST_HOOKS="1",
           QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"))
p = subprocess.Popen([exe, "--selftest-idle"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
failed = []
LONG = ("01 - Overture (Full Orchestra, Final Mix, Revised for the Tuesday Matinee, "
        "Do Not Use the Old One) v12 FINAL FINAL really the last one this time")
if short: LONG = "Song"
try:
    r = e.Remote(PORT)
    e.wait_for(lambda: r.ask("/quewi/query/version", "/quewi/reply/version"), "quewi up")
    d = tempfile.mkdtemp()
    wav = os.path.join(d, LONG + ".wav")
    with wave.open(wav, "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(48000); w.writeframes(b"\0" * 4 * 4800)
    missing = os.path.join(d, "a folder that was on the other laptop", "and another one inside it",
                           LONG + " (missing).wav")
    missing_video = missing.replace(".wav", ".mp4")

    # (type, number, long name?) - every type the Inspector edits.
    cues = [("audio", 1), ("audio", 2), ("memo", 3), ("fade", 4), ("start", 5), ("stop", 6), ("goto", 7),
            ("group", 8), ("video", 9), ("image", 10), ("text", 11), ("light", 12), ("light-fade", 13),
            ("osc", 14), ("midi", 15), ("msc", 16), ("wait", 17), ("pause", 18), ("load", 19), ("reset", 20),
            ("devamp", 21), ("audio", 22)]
    for t, n in cues:
        r.send("/quewi/cue/add", t, float(n), f"{t} {LONG}")
        time.sleep(0.05)
    time.sleep(1)
    ids = {int(c["number"]): c["id"] for c in (r.cues() or []) if "id" in c}
    def put(n, field, value):
        r.send(f"/quewi/cue/{n}/set/{field}", value); time.sleep(0.05)
    put(1, "filePath", wav)
    put(2, "filePath", missing)            # "Decode failed: ..." under the waveform
    put(22, "filePath", missing)
    put(9, "filePath", missing_video)
    put(10, "filePath", missing_video.replace(".mp4", ".png"))
    put(11, "text", LONG + " " + LONG)
    put(3, "notes", (LONG + " ") * 6)
    put(14, "address", "/" + LONG.replace(" ", "/"))
    put(14, "rawArgs", LONG)
    put(15, "portName", "A MIDI interface with a very long name " + LONG)
    put(16, "portName", "A MIDI interface with a very long name " + LONG)
    put(16, "qPath", LONG)
    if ids:
        for n in (4, 5, 6, 7, 18, 19, 20, 21):
            put(n, "targetId", ids.get(1, ""))
        put(13, "targetId", ids.get(12, ""))
    time.sleep(1)

    def metrics():
        v = r.ask("/quewi/test/inspectorMetrics", "/quewi/test/reply/inspectorMetrics")
        return json.loads(v[0]) if v else None
    def set_width(px):
        r.ask("/quewi/test/inspectorWidth", "/quewi/test/reply/inspectorWidth", px); time.sleep(0.4)

    has_designs = r.ask("/quewi/test/inspectorDesign", "/quewi/test/reply/inspectorDesign") is not None
    designs = ["classic", "new"] if has_designs else ["classic"]
    worst = {}
    for design in designs:
        if has_designs:
            # Switching design (View -> Inspector Design) keeps the panel's width.
            r.send("/quewi/cue/select", 1.0); set_width(400)
            before = metrics()
            now = r.ask("/quewi/test/inspectorDesign", "/quewi/test/reply/inspectorDesign", design); time.sleep(0.6)
            after = metrics()
            if not now or now[0] != design: failed.append(f"couldn't switch the Inspector to {design} ({now})")
            if before and after and before["dock"] != after["dock"]:
                failed.append(f"switching to {design} changed the Inspector {before['dock']} -> {after['dock']}")
        for floating in (0, 1):
            r.send("/quewi/test/inspectorFloat", floating); time.sleep(0.6)
            for win in ((1280, 800), (1440, 900)):
                r.send("/quewi/test/windowSize", *win); time.sleep(0.6)
                for want in (300, 420, 560):
                    r.send("/quewi/cue/select", 3.0); time.sleep(0.3)
                    if floating: r.send("/quewi/test/inspectorFloatSize", want, 700); time.sleep(0.4)
                    else: set_width(want)
                    base = metrics()
                    if base is None:
                        failed.append("no /quewi/test/inspectorMetrics reply (old build?)"); raise SystemExit
                    where = f"{design} {'floating' if floating else 'docked'} {win[0]}x{win[1]} @{base['dock']}"
                    # (Docked in a 1280 px window it stops near 428: the cue list keeps the rest.)
                    if abs(base["dock"] - want) > 6 and (floating or want <= 420):
                        failed.append(f"{where}: couldn't set the Inspector to {want} px")
                    for _ in range(2):
                        for t, n in cues:
                            r.send("/quewi/cue/select", float(n)); time.sleep(0.25)
                            m = metrics()
                            if m is None: failed.append(f"{where}: no reply on cue {n}"); continue
                            tag = f"{where}: cue {n} ({t})"
                            if verbose: print(tag, m)
                            key = (design, t)
                            worst[key] = max(worst.get(key, 0), m["contentMin"])
                            if m["dock"] != base["dock"]:
                                failed.append(f"{tag} changed the Inspector {base['dock']} -> {m['dock']}")
                            if m["overhang"] > 0:
                                failed.append(f"{tag}: controls stick out {m['overhang']} px past the panel's edge "
                                              f"(content {m['content']}, panel {m['viewport']}) {m['widest']}")
                            if m["content"] != m["viewport"]:
                                failed.append(f"{tag}: the contents are {m['content']} px wide in a "
                                              f"{m['viewport']} px panel {m['widest']}")
                            if m.get("crushed"):
                                failed.append(f"{tag}: fields squeezed too small to use: {m['crushed']}")
                            if m["windowMin"] > base["windowMin"] or m["windowMin"] > win[0]:
                                failed.append(f"{tag}: the window's minimum width grew "
                                              f"{base['windowMin']} -> {m['windowMin']} (window {win[0]})")
                            if m["dockMin"] > 340:
                                failed.append(f"{tag}: the Inspector's own minimum is {m['dockMin']} px")
        r.send("/quewi/test/inspectorFloat", 0); time.sleep(0.5)
    for (design, t), w in sorted(worst.items()):
        print(f"  {design:8s} {t:11s} contents ask for at most {w} px")
except SystemExit:
    pass
finally:
    p.terminate(); p.wait(10)
seen = []
for f in failed:
    if f not in seen: seen.append(f)
for f in seen[:60]: print("FAIL", f)
if len(seen) > 60: print(f"... and {len(seen) - 60} more")
print("PASS long names never widen, clip or squeeze the Inspector" if not failed else f"{len(seen)} failure(s)")
sys.exit(1 if failed else 0)
