"""End-to-end: the Show Recorder inside the real app.

Runs a quewi offscreen with a made-up 16-channel "Test Console" input (test
hooks; no audio hardware, settings in a throwaway ini), then over OSC:
records, fires three cues (each GO must land as a marker), adds a manual
marker, stops, and reads the files back:

  * the .wav is RIFF/WAVE, 16 channels, 48 kHz, 24-bit, with bext, iXML
    (show, track names), cue + adtl labels for every GO and the manual marker;
  * the .quewirec sidecar is JSON with the same markers, finalized;
  * the .csv and .txt sidecars exist.

    python tests/e2e/show_recorder.py build/windows-release/quewi.exe
"""
import glob, json, os, struct, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import collab_e2e as e

exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/windows-release/quewi.exe")
PORT = 53691
tmp = tempfile.mkdtemp(prefix="quewi-rec-")
out = os.path.join(tmp, "SSD", "Recordings")
os.makedirs(out)
env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QUEWI_OSC_PORT=str(PORT), QUEWI_TEST_HOOKS="1",
           QUEWI_RECORD_FAKE="16", QUEWI_RECORD_SETTINGS=os.path.join(tmp, "recorder.ini"),
           QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"))
env.pop("QUEWI_COLLAB_PORT", None)
failed = []


def check(label, ok):
    print(("PASS " if ok else "FAIL ") + label, flush=True)
    if not ok:
        failed.append(label)


def chunks(path):
    """Top-level chunks of a RIFF/RF64 file: {id: [bytes, …]}."""
    data = open(path, "rb").read()
    found = {}
    head = data[:4]
    i = 12
    while i + 8 <= len(data):
        cid = data[i:i + 4].decode("latin-1")
        size = struct.unpack("<I", data[i + 4:i + 8])[0]
        if cid == "data" and size == 0xFFFFFFFF:
            break
        found.setdefault(cid, []).append(data[i + 8:i + 8 + size])
        i += 8 + size + (size & 1)
    return head, data[8:12], found


p = subprocess.Popen([exe, "--selftest-idle"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    r = e.Remote(PORT)
    e.wait_for(lambda: r.ask("/quewi/query/version", "/quewi/reply/version"), "quewi up")
    for n, name in ((1.0, "House to half"), (2.0, "Overture"), (3.0, "Act 1 Scene 1")):
        r.send("/quewi/cue/add", "memo", n, name)
    time.sleep(0.5)
    r.send("/quewi/test/recordSetup", out)
    time.sleep(0.5)

    def state():
        v = r.ask("/quewi/query/record", "/quewi/reply/record")
        return json.loads(v[0]) if v else None

    s = state()
    check(f"ready to record ({s})", s and s["why"] == "" and not s["recording"])
    r.send("/quewi/record/start")
    s = e.wait_for(lambda: (lambda x: x if x and x["recording"] else None)(state()), "recording")
    check("recording started", bool(s))
    time.sleep(1.0)
    for n in (1.0, 2.0, 3.0):
        r.send("/quewi/cue/start", n)
        time.sleep(0.6)
    r.send("/quewi/record/marker", "Mic 4 crackle")
    time.sleep(0.6)
    s = state()
    check(f"4 markers while rolling, timecode running ({s})",
          s and s["markers"] == 4 and len(s["timecode"]) == 11 and s["dropouts"] == 0)
    r.send("/quewi/record/stop")
    s = e.wait_for(lambda: (lambda x: x if x and not x["recording"] else None)(state()), "stopped")
    check("stopped", bool(s))
    time.sleep(0.5)
finally:
    p.terminate(); p.wait(10)

wavs = glob.glob(os.path.join(out, "*.wav"))
check(f"one take written to the chosen folder: {wavs}", len(wavs) == 1)
if wavs:
    wav = wavs[0]
    base = wav[:-4]
    check(f"named from the show: {os.path.basename(wav)}", os.path.basename(wav).startswith("E2E Show ") and "T1" in wav)
    head, form, c = chunks(wav)
    check(f"RIFF/WAVE ({head}, {form})", head in (b"RIFF", b"RF64") and form == b"WAVE")
    fmt = c.get("fmt ", [b""])[0]
    if len(fmt) >= 16:
        tag, ch, rate, _, _, bits = struct.unpack("<HHIIHH", fmt[:16])
        check(f"16 ch, 48 kHz, 24-bit (got {ch} ch, {rate}, {bits}-bit)", ch == 16 and rate == 48000 and bits == 24)
    else:
        check("fmt chunk", False)
    data = c.get("data", [b""])[0]
    secs = len(data) / (16 * 3 * 48000)
    check(f"about 3 s of audio ({secs:.2f} s)", 2.0 < secs < 6.0)
    check("bext chunk", "bext" in c and b"quewi" in c["bext"][0])
    ixml = b"".join(c.get("iXML", []))
    check("iXML with the show and track names", b"E2E Show" in ixml and b"Lead Vox" in ixml and b"TIMECODE_RATE" in ixml)
    check("cue chunk with 4 points", "cue " in c and struct.unpack("<I", c["cue "][0][:4])[0] == 4)
    adtl = b"".join(x for x in c.get("LIST", []) if x[:4] == b"adtl")
    check("marker labels name the cues", b"Overture" in adtl and b"Act 1 Scene 1" in adtl and b"Mic 4 crackle" in adtl)
    try:
        rec = json.load(open(base + ".quewirec", encoding="utf-8"))
        kinds = [m.get("kind") for m in rec.get("markers", [])]
        check(f".quewirec: finalized, markers {kinds}", rec.get("finalized") is True and kinds.count("go") == 3 and "manual" in kinds)
    except Exception as ex:
        check(f".quewirec readable ({ex})", False)
    check(".csv and .txt sidecars", os.path.exists(base + ".csv") and os.path.exists(base + ".txt"))
print("files in", out)
print("PASS show recorder" if not failed else f"{len(failed)} failure(s)")
sys.exit(1 if failed else 0)
