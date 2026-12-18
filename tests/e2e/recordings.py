"""End-to-end: Show Recorder phase 2 inside the real app — open a take, split it
back into stems, and make a cue from part of it.

Runs a quewi offscreen with a made-up 4-channel "Test Console" (test hooks; no
audio hardware, settings in a throwaway ini), then over OSC:

  * records ~3 s with two GO markers (phase 1, as in show_recorder.py);
  * opens the take (/quewi/test/openRecording) — a Recording window with 4
    stems named from the recording;
  * exports every stem (/quewi/test/recordingExport): 4 mono 48 kHz WAVs, the
    take's length, each named after its stem, the take itself untouched;
  * mixes seconds 0.5–1.5 to a file and adds it as a cue
    (/quewi/test/recordingMakeCue): a stereo WAV of ~1 s and one more cue.

    python tests/e2e/recordings.py build/windows-release/quewi.exe
"""
import glob, hashlib, json, os, struct, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import collab_e2e as e

exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/windows-release/quewi.exe")
PORT = 53693
tmp = tempfile.mkdtemp(prefix="quewi-recs-")
out = os.path.join(tmp, "SSD", "Recordings")
os.makedirs(out)
env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QUEWI_OSC_PORT=str(PORT), QUEWI_TEST_HOOKS="1",
           QUEWI_RECORD_FAKE="4", QUEWI_RECORD_SETTINGS=os.path.join(tmp, "recorder.ini"),
           QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"))
env.pop("QUEWI_COLLAB_PORT", None)
failed = []


def check(label, ok):
    print(("PASS " if ok else "FAIL ") + label, flush=True)
    if not ok:
        failed.append(label)


def wav_info(path):
    """(channels, rate, bits, frames) of a RIFF/RF64 WAV."""
    data = open(path, "rb").read()
    i, fmt, frames, ds64_frames = 12, None, 0, None
    while i + 8 <= len(data):
        cid = data[i:i + 4]
        size = struct.unpack("<I", data[i + 4:i + 8])[0]
        if cid == b"ds64":
            ds64_frames = struct.unpack("<Q", data[i + 8 + 16:i + 8 + 24])[0]
        if cid == b"fmt ":
            fmt = struct.unpack("<HHIIHH", data[i + 8:i + 24])
        if cid == b"data":
            n = len(data) - (i + 8) if size == 0xFFFFFFFF else size
            if fmt:
                frames = n // (fmt[1] * fmt[5] // 8)
            break
        i += 8 + size + (size & 1)
    if not fmt:
        return None
    return fmt[1], fmt[2], fmt[5], (ds64_frames if ds64_frames else frames)


def sha(path):
    return hashlib.sha1(open(path, "rb").read()).hexdigest()


p = subprocess.Popen([exe, "--selftest-idle"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    r = e.Remote(PORT)
    e.wait_for(lambda: r.ask("/quewi/query/version", "/quewi/reply/version"), "quewi up")
    for n, name in ((1.0, "Overture"), (2.0, "Act 1")):
        r.send("/quewi/cue/add", "memo", n, name)
    time.sleep(0.5)
    r.send("/quewi/test/recordSetup", out)
    time.sleep(0.5)

    def rec_state():
        v = r.ask("/quewi/query/record", "/quewi/reply/record")
        return json.loads(v[0]) if v else None

    r.send("/quewi/record/start")
    check("recording", bool(e.wait_for(lambda: (lambda x: x if x and x["recording"] else None)(rec_state()), "recording")))
    time.sleep(1.0)
    for n in (1.0, 2.0):
        r.send("/quewi/cue/start", n)
        time.sleep(0.8)
    time.sleep(0.5)
    r.send("/quewi/record/stop")
    e.wait_for(lambda: (lambda x: x if x and not x["recording"] else None)(rec_state()), "stopped")
    time.sleep(0.8)

    takes = glob.glob(os.path.join(out, "*.quewirec"))
    check(f"a take to open: {takes}", len(takes) == 1)
    take = takes[0]
    wav = take[:-len(".quewirec")] + ".wav"
    before = sha(wav)
    info = wav_info(wav)
    check(f"take is 4 ch 48 kHz ({info})", info and info[0] == 4 and info[1] == 48000)

    def recordings():
        v = r.ask("/quewi/query/recordings", "/quewi/reply/recordings")
        return json.loads(v[0])["windows"] if v else None

    r.send("/quewi/test/openRecording", take)
    w = e.wait_for(lambda: (lambda x: x[0] if x else None)(recordings()), "recording window open")
    check(f"opened: {w and w['stems']}", bool(w) and len(w["stems"]) == 4)
    check("stem names come from the recording", bool(w) and w["stems"][:2] == ["Lead Vox", "Kick"])
    check(f"two GO markers in the take ({w and w['markers']})", bool(w) and w["markers"] >= 2)

    # Opening the same take again brings the same window forward.
    r.send("/quewi/test/openRecording", wav)
    time.sleep(0.8)
    check("opening it again doesn't open a second window", len(recordings() or []) == 1)

    stems_dir = os.path.join(tmp, "Stems for Sam")
    r.send("/quewi/test/recordingExport", stems_dir)

    def exported():
        x = recordings()
        le = x and x[0].get("lastExport")
        return le if le and "ok" in le else None

    le = e.wait_for(exported, "stems exported", timeout=60)
    check(f"export finished: {le}", bool(le) and le["ok"] and len(le["files"]) == 4)
    files = sorted(glob.glob(os.path.join(stems_dir, "*.wav")))
    check(f"4 stem files: {[os.path.basename(f) for f in files]}", len(files) == 4)
    for f in files:
        i = wav_info(f)
        check(f"{os.path.basename(f)}: mono, 48 kHz, take length ({i})",
              i and i[0] == 1 and i[1] == 48000 and info and abs(i[3] - info[3]) <= 1)
    check("stems are named after the mics", any("Lead Vox" in f for f in files) and any("Kick" in f for f in files))

    def cue_count():
        v = r.ask("/quewi/query/cues", "/quewi/reply/cues")
        try:
            return len(json.loads(v[0]))
        except Exception:
            return None

    n_before = cue_count()
    clip = os.path.join(tmp, "From the show.wav")
    r.send("/quewi/test/recordingMakeCue", clip, 0.5, 1.5)
    e.wait_for(lambda: os.path.exists(clip) and (cue_count() or 0) > (n_before or 0), "cue made", timeout=60)
    ci = wav_info(clip) if os.path.exists(clip) else None
    check(f"selection mixed to a stereo file of ~1 s ({ci})",
          ci and ci[0] == 2 and ci[1] == 48000 and abs(ci[3] - 48000) <= 2)
    check(f"one more cue in the show ({n_before} → {cue_count()})",
          n_before is not None and (cue_count() or 0) == n_before + 1)

    check("the take itself is untouched", sha(wav) == before)
finally:
    p.terminate(); p.wait(10)

print("files in", tmp)
print("PASS recordings" if not failed else f"{len(failed)} failure(s)")
sys.exit(1 if failed else 0)
