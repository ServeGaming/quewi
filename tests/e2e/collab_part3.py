"""End-to-end check of collaboration Part 3: real quewi processes, no windows.

  * a guest's GO fires the guest's own standby cue on the host (the host's
    playhead doesn't move), and the old "the host's next cue" mode still works;
  * a list the host doesn't share never reaches guests (nor do its files), and
    un-sharing / re-sharing live updates everyone;
  * per-cue "plays on": cue A plays on one guest, cue B on the host, while the
    Sound role points at the other guest; a cue set to a computer that isn't
    there falls back to the role.

    python tests/e2e/collab_part3.py build/windows-release/quewi.exe

Needs Qt's bin on PATH (Windows). Audio is silent WAVs. Kills only the
processes it started.
"""
import glob
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import time
import wave

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import collab_e2e as base  # noqa: E402  (OSC helpers, launch, check)

EXE = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/windows-release/quewi.exe")
base.EXE = EXE
CODE = "135791"
base.COLLAB_PORT = 53690
HOST_OSC, A_OSC, B_OSC = 53681, 53682, 53683

Remote, names, wait_for, check, launch = base.Remote, base.names, base.wait_for, base.check, base.launch


def silent_wav(path, seconds):
    with wave.open(path, "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(48000)
        w.writeframes(b"\0\0\0\0" * int(48000 * seconds))


def state(r):
    v = r.ask("/quewi/test/collabState", "/quewi/test/reply/collabState")
    return json.loads(v[0]) if v else None


def playing(r):
    v = r.ask("/quewi/query/playingCues", "/quewi/reply/playingCues")
    return None if v is None else sorted(round(c.get("number", 0), 3) for c in json.loads(v[0]))


def main():
    host, a, b = Remote(HOST_OSC), Remote(A_OSC), Remote(B_OSC)
    tmpdir = tempfile.mkdtemp(prefix="quewi-e2e3-")
    long_wav = os.path.join(tmpdir, "p3-long.wav")
    silent_wav(long_wav, 30)
    secret_wav = os.path.join(tmpdir, "p3-secret.wav")
    silent_wav(secret_wav, 1)

    launch(HOST_OSC, "--collab-host", CODE, name="p3host")
    wait_for(lambda: host.ask("/quewi/query/version", "/quewi/reply/version"), "host up")
    host.send("/quewi/cue/add", "memo", 1.0, "Top")
    for n in (2.0, 3.0, 4.0):
        host.send("/quewi/cue/add", "audio", n, f"Track {int(n)}")
    wait_for(lambda: (names(host) or [None])[-1] == "Track 4", "host cues")
    for n in (2, 3, 4):
        host.send(f"/quewi/cue/{n}/set/filePath", long_wav)
        host.send(f"/quewi/cue/{n}/set/gainDb", -96.0)
    time.sleep(0.5)
    host.send("/quewi/cue/select", 2.0)                # the host's standby: cue 2

    join = ["--collab-join", f"127.0.0.1:{base.COLLAB_PORT}", "--collab-code", CODE]
    launch(A_OSC, *join, "--collab-name", "Sam", name="p3guestA")
    launch(B_OSC, *join, "--collab-name", "Priya", name="p3guestB")
    want = names(host)
    wait_for(lambda: names(a) == want and want, "A snapshot")
    wait_for(lambda: names(b) == want and want, "B snapshot")
    h = hashlib.sha1(long_wav.encode()).hexdigest()
    cache = os.environ.get("LOCALAPPDATA", os.path.expanduser("~"))
    wait_for(lambda: glob.glob(os.path.join(cache, "**", "collab", h, "p3-long.wav"), recursive=True),
             "track in the guests' cache", timeout=20)

    # ── 1. A guest's GO fires the guest's own standby cue ────────────────
    a.send("/quewi/cue/select", 3.0)
    time.sleep(0.8)
    a.send("/quewi/go")
    check("a guest's GO plays the guest's selected cue (3) on the host",
          wait_for(lambda: (playing(host) or []) == [3.0], "host plays 3"))
    hs = state(host)
    check("... and the host's own standby stays on cue 2", hs and hs["standby"] == 2.0)
    check("... and the guest's playhead moves on to cue 4",
          wait_for(lambda: (state(a) or {}).get("standby") == 4.0, "A standby 4"))
    host.send("/quewi/panic")
    wait_for(lambda: playing(host) == [], "host quiet")

    host.send("/quewi/test/guestGoMode", 0)          # the old way: the host's next cue
    time.sleep(1.0)
    a.send("/quewi/cue/select", 3.0)
    time.sleep(0.5)
    a.send("/quewi/go")
    check("in \"the host's next cue\" mode a guest's GO plays the host's standby (2)",
          wait_for(lambda: (playing(host) or []) == [2.0], "host plays 2"))
    host.send("/quewi/panic")
    wait_for(lambda: playing(host) == [], "host quiet")
    host.send("/quewi/test/guestGoMode", 1)
    host.send("/quewi/cue/select", 2.0)
    time.sleep(0.5)

    # ── 2. Sharing only some lists ───────────────────────────────────────
    host.send("/quewi/test/addList", "Secret")
    check("a new list reaches the guests while shared",
          wait_for(lambda: "Secret" in ((state(a) or {}).get("lists") or []), "A sees Secret"))
    host.send("/quewi/test/share", "Secret", 0)
    check("un-sharing it live removes it from guest A",
          wait_for(lambda: "Secret" not in ((state(a) or {}).get("lists") or ["Secret"]), "A loses Secret"))
    check("... and from guest B",
          wait_for(lambda: "Secret" not in ((state(b) or {}).get("lists") or ["Secret"]), "B loses Secret"))
    check("... the host keeps it", "Secret" in ((state(host) or {}).get("lists") or []))

    # Host edits in the hidden list stay on the host, files included.
    host.send("/quewi/test/showList", "Secret")
    time.sleep(0.5)
    host.send("/quewi/cue/add", "audio", 50.0, "Hidden track")
    wait_for(lambda: "Hidden track" in (names(host) or []), "hidden cue on host")
    host.send("/quewi/cue/50/set/filePath", secret_wav)
    time.sleep(3.0)
    hs2 = hashlib.sha1(secret_wav.encode()).hexdigest()
    check("a hidden list's audio file is never fetched by guests",
          not glob.glob(os.path.join(cache, "**", "collab", hs2), recursive=True))
    check("guests still don't have the hidden list",
          "Secret" not in ((state(a) or {}).get("lists") or ["Secret"]))

    # A late joiner never sees it either.
    c = Remote(53684)
    launch(53684, *join, "--collab-name", "Late", name="p3guestC")
    wait_for(lambda: c.ask("/quewi/query/version", "/quewi/reply/version"), "C up")
    check("a guest joining later doesn't get the hidden list",
          wait_for(lambda: (state(c) or {}).get("lists") == ["Main"] or
                   (state(c) or {}).get("lists") == (state(a) or {}).get("lists"), "C lists"))
    check("... (its lists are exactly the shared ones)",
          "Secret" not in ((state(c) or {}).get("lists") or ["Secret"]))
    base.procs[-1].terminate()
    base.procs[-1].wait(10)

    host.send("/quewi/test/share", "Secret", 1)
    check("re-sharing brings it back to the guests",
          wait_for(lambda: "Secret" in ((state(a) or {}).get("lists") or []), "A gets Secret back"))
    a.send("/quewi/test/showList", "Secret")
    check("... with the cue the host added while it was hidden",
          wait_for(lambda: "Hidden track" in (names(a) or []), "A sees hidden track"))
    a.send("/quewi/test/showList", "Main")
    host.send("/quewi/test/showList", "Main")
    time.sleep(0.5)

    # ── 3. Per-cue "plays on" ────────────────────────────────────────────
    host.send("/quewi/test/setRole", "sound", "Priya")      # Sound → guest B
    time.sleep(0.8)
    host.send("/quewi/test/playsOn", 2.0, "Sam")            # cue 2 → guest A
    host.send("/quewi/cue/3/set/playsOn", "host")           # cue 3 → the host (plain OSC set)
    def plays_on_set():
        v2 = host.ask("/quewi/query/cue", "/quewi/reply/cue", 2.0)
        v3 = a.ask("/quewi/query/cue", "/quewi/reply/cue", 3.0)
        return (v2 and json.loads(v2[0]).get("playsOn", "").startswith("{")
                and v3 and json.loads(v3[0]).get("playsOn") == "host")
    check("the choices are cue fields that sync to guests", wait_for(plays_on_set, "playsOn set"))

    for n in (2.0, 3.0, 4.0):
        host.send("/quewi/cue/select", n)
        time.sleep(0.4)
        host.send("/quewi/go")
        time.sleep(0.4)
    check("cue 2 (plays on Sam) plays on guest A",
          wait_for(lambda: 2.0 in (playing(a) or []), "A plays 2"))
    check("cue 3 (plays on the host) plays on the host",
          wait_for(lambda: 3.0 in (playing(host) or []), "host plays 3"))
    check("cue 4 (default) follows the Sound role to guest B",
          wait_for(lambda: 4.0 in (playing(b) or []), "B plays 4"))
    check("... and nothing plays twice",
          (playing(a) or []) == [2.0] and (playing(b) or []) == [4.0] and (playing(host) or []) == [3.0])
    host.send("/quewi/panic")
    check("Panic stops guest A too (it plays a cue without having a role)",
          wait_for(lambda: playing(a) == [], "A quiet"))
    wait_for(lambda: playing(b) == [] and playing(host) == [], "all quiet")

    # Sam leaves: cue 2 falls back to the Sound role (Priya).
    base.procs[1].terminate()
    base.procs[1].wait(10)
    time.sleep(1.5)
    host.send("/quewi/cue/select", 2.0)
    time.sleep(0.4)
    host.send("/quewi/go")
    check("with Sam gone, cue 2 falls back to the Sound role (guest B)",
          wait_for(lambda: 2.0 in (playing(b) or []), "B plays 2"))
    check("... not on the host", 2.0 not in (playing(host) or []))
    host.send("/quewi/panic")


if __name__ == "__main__":
    ok = True
    try:
        main()
    except AssertionError as e:
        print("FAIL", e)
        ok = False
    finally:
        for p in base.procs:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(10)
                except subprocess.TimeoutExpired:
                    p.kill()
    failed = [l for l, c in base.results if not c]
    print(f"{len(base.results) - len(failed)} passed, {len(failed)} failed")
    sys.exit(0 if ok and not failed else 1)
