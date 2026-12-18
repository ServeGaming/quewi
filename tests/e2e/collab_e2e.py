"""End-to-end check of collaboration: real quewi processes, no windows.

Starts a host and two guests from a built quewi.exe (offscreen, each with its
own OSC port, the host listening on 127.0.0.1 only), drives them over OSC and
checks every copy of the show agrees. Run:

    python tests/e2e/collab_e2e.py build/windows-release/quewi.exe

Needs Qt's bin on PATH (Windows). Kills only the processes it started.
"""
import json
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time
import wave
import glob
import hashlib

EXE = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/windows-release/quewi.exe")
CODE = "246810"
COLLAB_PORT = 53670
HOST_OSC, A_OSC, B_OSC = 53611, 53612, 53613


# ── minimal OSC ─────────────────────────────────────────────────────────────
def _pad(b):
    return b + b"\0" * (4 - len(b) % 4)


def osc_msg(addr, *args):
    tags, data = ",", b""
    for a in args:
        if isinstance(a, bool):
            tags += "T" if a else "F"
        elif isinstance(a, int):
            tags += "i"; data += struct.pack(">i", a)
        elif isinstance(a, float):
            tags += "f"; data += struct.pack(">f", a)
        else:
            tags += "s"; data += _pad(str(a).encode())
    return _pad(addr.encode()) + _pad(tags.encode()) + data


def osc_parse(pkt):
    def rd_str(i):
        j = pkt.index(b"\0", i)
        s = pkt[i:j].decode()
        return s, (j + 4) & ~3
    addr, i = rd_str(0)
    tags, i = rd_str(i)
    args = []
    for t in tags[1:]:
        if t == "s":
            s, i = rd_str(i); args.append(s)
        elif t == "i":
            args.append(struct.unpack(">i", pkt[i:i + 4])[0]); i += 4
        elif t == "f":
            args.append(struct.unpack(">f", pkt[i:i + 4])[0]); i += 4
        elif t in "TF":
            args.append(t == "T")
    return addr, args


class Remote:
    def __init__(self, port):
        self.port = port
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.settimeout(0.5)

    def send(self, addr, *args):
        self.sock.sendto(osc_msg(addr, *args), ("127.0.0.1", self.port))

    def ask(self, addr, reply, *args, tries=6):
        for _ in range(tries):
            self.send(addr, *args)
            end = time.time() + 0.6
            while time.time() < end:
                try:
                    pkt, _ = self.sock.recvfrom(65536)
                except socket.timeout:
                    break
                except ConnectionResetError:
                    # Windows: "port unreachable" while quewi is still starting.
                    time.sleep(0.2)
                    break
                a, v = osc_parse(pkt)
                if a == reply:
                    return v
        return None

    def cues(self):
        v = self.ask("/quewi/query/cues", "/quewi/reply/cues")
        return json.loads(v[0]) if v else None


def names(r):
    data = r.cues()
    if data is None:
        return None
    rows = data["cues"] if isinstance(data, dict) and "cues" in data else data
    return [c.get("name") for c in rows]


def wait_for(fn, what, timeout=15.0):
    end = time.time() + timeout
    last = None
    while time.time() < end:
        last = fn()
        if last:
            return last
        time.sleep(0.2)
    raise AssertionError(f"timed out: {what} (last: {last})")


procs = []


def identity_file(name):
    return os.path.join(tempfile.gettempdir(), f"quewi-e2e-{name}-identity.ini")


def launch(osc_port, *args, name):
    # Each copy is its own "computer": its own machine id / funny name, kept in
    # a file of its own so the user's real settings are never touched.
    ident = identity_file(name)
    if os.path.exists(ident):
        os.remove(ident)
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QUEWI_OSC_PORT=str(osc_port),
               QUEWI_COLLAB_PORT=str(COLLAB_PORT), QUEWI_COLLAB_BIND="127.0.0.1",
               # Guests fetch files even though they share this disk; the host
               # lets guests GO.
               QUEWI_COLLAB_FETCH_ALL="1", QUEWI_COLLAB_ALLOW_GO="1",
               # /quewi/test/showMode and /quewi/test/grab; real text in grabs.
               QUEWI_TEST_HOOKS="1", QUEWI_IDENTITY_FILE=ident, QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"))
    log = open(os.path.join(tempfile.gettempdir(), f"quewi-e2e-{name}.log"), "w")
    p = subprocess.Popen([EXE, "--selftest-idle", *args], env=env, stdout=log, stderr=log)
    procs.append(p)
    return p


results = []


def check(label, cond):
    results.append((label, bool(cond)))
    print(("PASS " if cond else "FAIL ") + label, flush=True)


def main():
    host = Remote(HOST_OSC)
    a = Remote(A_OSC)
    b = Remote(B_OSC)

    launch(HOST_OSC, "--collab-host", CODE, name="host")
    wait_for(lambda: host.ask("/quewi/query/version", "/quewi/reply/version"), "host up")
    # A show on the host before anyone joins.
    host.send("/quewi/cue/add", "memo", 1.0, "Alpha")
    host.send("/quewi/cue/add", "memo", 2.0, "Bravo")
    wait_for(lambda: (names(host) or [None])[-1] == "Bravo", "host cues")

    join = ["--collab-join", f"127.0.0.1:{COLLAB_PORT}", "--collab-code", CODE]
    launch(A_OSC, *join, "--collab-name", "Sam", name="guestA")
    launch(B_OSC, *join, "--collab-name", "Priya", name="guestB")
    want = names(host)
    check("guest A got the host's show on join",
          wait_for(lambda: names(a) == want and want, "A snapshot"))
    check("guest B got the host's show on join",
          wait_for(lambda: names(b) == want and want, "B snapshot"))

    # Host edits reach both guests.
    host.send("/quewi/cue/1/set/name", "Alpha (host)")
    check("host edit reaches guest A", wait_for(lambda: (names(a) or [""])[0] == "Alpha (host)", "A sees host edit"))
    check("host edit reaches guest B", wait_for(lambda: (names(b) or [""])[0] == "Alpha (host)", "B sees host edit"))

    # A guest's edit goes to the host and on to the other guest.
    a.send("/quewi/cue/2/set/name", "Bravo (Sam)")
    check("guest edit reaches the host", wait_for(lambda: (names(host) or ["", ""])[1] == "Bravo (Sam)", "host sees A"))
    check("guest edit reaches the other guest", wait_for(lambda: (names(b) or ["", ""])[1] == "Bravo (Sam)", "B sees A"))

    # Edit history: everyone sees who changed what, with the editor's name.
    def history(r):
        v = r.ask("/quewi/test/history", "/quewi/test/reply/history")
        return json.loads(v[0]) if v else None
    def has_sam_rename(r):
        h = history(r)
        return h and any(x["who"] == "Sam" and "Bravo (Sam)" in x["text"] for x in h["entries"])
    check("the host's history says Sam renamed the cue", wait_for(lambda: has_sam_rename(host), "host history"))
    check("the other guest's history says Sam renamed it too", wait_for(lambda: has_sam_rename(b), "B history"))
    hh = history(host)
    check("the host's own edit is under the host's name",
          hh and any(x["who"] == hh["me"] and "Alpha (host)" in x["text"] for x in hh["entries"]))

    # A guest adds a cue; then the host undoes it (guest edits are undoable on the host).
    b.send("/quewi/cue/add", "memo", 3.0, "Charlie (Priya)")
    check("guest add reaches host + other guest",
          wait_for(lambda: names(host) == names(a) == ["Alpha (host)", "Bravo (Sam)", "Charlie (Priya)"], "add"))
    host.send("/quewi/undo")
    check("host undo of a guest's add reaches everyone",
          wait_for(lambda: names(host) == names(a) == names(b) == ["Alpha (host)", "Bravo (Sam)"], "undo"))

    # Move on a guest (cue 2 to row 0).
    a.send("/quewi/cue/2/move", 0)
    check("guest move reaches everyone",
          wait_for(lambda: names(host) == names(b) == ["Bravo (Sam)", "Alpha (host)"], "move"))

    # Remove on the host.
    host.send("/quewi/cue/remove", 1.0)
    check("host remove reaches everyone",
          wait_for(lambda: names(a) == names(b) == ["Bravo (Sam)"], "remove"))

    # GO from a guest: refused while the host hasn't allowed it (host state
    # unchanged; this build's default is "only the host GOs").
    host.send("/quewi/cue/add", "wait", 5.0, "Wait 5")
    wait_for(lambda: names(a) == ["Bravo (Sam)", "Wait 5"], "wait cue on A")

    # Files: an audio cue on the host whose file the guests don't have at
    # that path. Guests fetch it into their cache.
    tmpdir = tempfile.mkdtemp(prefix="quewi-e2e-")
    wav = os.path.join(tmpdir, "host-only-tone.wav")
    with wave.open(wav, "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(48000)
        w.writeframes(b"\0\0\0\0" * 48000)
    host.send("/quewi/cue/add", "audio", 6.0, "Tone")
    wait_for(lambda: "Tone" in (names(a) or []), "audio cue on A")
    host.send("/quewi/cue/6/set/filePath", wav)

    def a_file():
        v = a.ask("/quewi/query/cue", "/quewi/reply/cue", 6.0)
        return v and json.loads(v[0]).get("filePath") == wav
    check("guest keeps the host's file path", wait_for(a_file, "A filePath"))

    # The file itself arrives in the guest's cache, byte for byte.
    h = hashlib.sha1(wav.encode()).hexdigest()
    base = os.environ.get("LOCALAPPDATA", os.path.expanduser("~"))
    def cached():
        hits = glob.glob(os.path.join(base, "**", "collab", h, "host-only-tone.wav"), recursive=True)
        return hits and open(hits[0], "rb").read() == open(wav, "rb").read() and hits[0]
    got = wait_for(cached, "file in guest cache", timeout=20)
    check(f"guest fetched the audio file from the host ({got})", got)

    # GO from a guest fires the host's standby cue (host allows guest GO, and
    # is set to "the host's next cue" — the default since Part 3 is the
    # guest's own next cue; tests/e2e/collab_part3.py covers that).
    host.send("/quewi/test/guestGoMode", 0)
    host.send("/quewi/cue/select", 6.0)
    time.sleep(0.5)
    a.send("/quewi/go")
    def host_playing():
        v = host.ask("/quewi/query/playingCues", "/quewi/reply/playingCues")
        return v and any(abs(c.get("number", 0) - 6.0) < 1e-6 for c in json.loads(v[0]))
    check("a guest's GO plays the cue on the host", wait_for(host_playing, "host playing after guest GO"))
    host.send("/quewi/panic")
    host.send("/quewi/test/guestGoMode", 1)

    # ── Shared outputs (docs/dev/collaboration.md, Part 2) ──────────────────
    # Sound is given to guest A: a GO on the host plays the track on A, not on
    # the host; auto-follow still carries on; Panic on the host stops A.
    wav2 = os.path.join(tmpdir, "host-only-long.wav")
    with wave.open(wav2, "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(48000)
        w.writeframes(b"\0\0\0\0" * 48000 * 4)
    host.send("/quewi/cue/add", "audio", 7.0, "Long tone")
    wait_for(lambda: "Long tone" in (names(a) or []), "cue 7 on A")
    host.send("/quewi/cue/7/set/filePath", wav2)
    h2 = hashlib.sha1(wav2.encode()).hexdigest()
    def a_has_wav2():
        hits = glob.glob(os.path.join(base, "**", "collab", h2, "host-only-long.wav"), recursive=True)
        return bool(hits)
    wait_for(a_has_wav2, "second file in the guests' cache", timeout=20)
    # Tone follows into Long tone on its own when it ends.
    host.send("/quewi/cue/6/set/continueMode", 2)
    time.sleep(0.5)

    def playing_numbers(r):
        v = r.ask("/quewi/query/playingCues", "/quewi/reply/playingCues")
        return None if v is None else sorted(round(c.get("number", 0), 3) for c in json.loads(v[0]))

    host.send("/quewi/test/setRole", "sound", "Sam")      # Sam = guest A, by the name it joined with
    time.sleep(1.0)
    host.send("/quewi/cue/select", 6.0)
    time.sleep(0.5)
    host.send("/quewi/go")
    check("with sound on guest A, a GO on the host plays the cue on A",
          wait_for(lambda: (playing_numbers(a) or []) == [6.0], "A plays cue 6", timeout=15))
    check("... and the host doesn't play it itself", playing_numbers(host) == [])
    check("auto-follow after a remotely played cue still advances on the host",
          wait_for(lambda: (playing_numbers(a) or []) == [7.0], "A plays cue 7 after 6 ends", timeout=15))
    check("... still nothing playing on the host", playing_numbers(host) == [])
    host.send("/quewi/panic")
    check("Panic on the host stops what A is playing",
          wait_for(lambda: playing_numbers(a) == [], "A silent after panic", timeout=10))

    # Names and machine ids: every copy is its own computer, and a name given
    # with --collab-name is kept (it didn't overwrite the stored one).
    def ident(name):
        try:
            return open(identity_file(name), encoding="utf-8").read()
        except OSError:
            return ""
    ids = [re.search(r"machineId=(\{[0-9a-fA-F-]+\})", ident(n)) for n in ("host", "guestA", "guestB")]
    check("each copy has its own machine id", all(ids) and len({m.group(1) for m in ids}) == 3)
    hostname = re.search(r"myName=(.+)", ident("host"))
    check("the host has a generated two-word name", bool(hostname) and len(hostname.group(1).strip().split()) == 2)
    check("a guest's --collab-name is kept, not written over the stored name",
          "Sam" not in ident("guestA") and "Priya" not in ident("guestB"))

    # Sound back to the host: plays here again.
    host.send("/quewi/test/setRole", "sound", "-")
    time.sleep(0.5)
    host.send("/quewi/cue/select", 6.0)
    time.sleep(0.5)
    host.send("/quewi/go")
    check("with no role assigned the host plays it itself again",
          wait_for(lambda: 6.0 in (playing_numbers(host) or []), "host plays cue 6 again", timeout=15))
    check("... and A doesn't", playing_numbers(a) == [])
    host.send("/quewi/panic")
    host.send("/quewi/cue/6/set/continueMode", 0)

    # Guest leaves: the host carries on.
    procs[1].terminate()
    procs[1].wait(10)
    host.send("/quewi/cue/2/set/name", "after A left")
    check("host and remaining guest carry on after a guest leaves",
          wait_for(lambda: (names(b) or [""])[0] == "after A left", "B after A left"))

    shots = os.environ.get("QUEWI_E2E_SHOTS", tmpdir)
    os.makedirs(shots, exist_ok=True)
    b.send("/quewi/test/grab", os.path.join(shots, "guest-editing.png"))

    # Show Mode on the host: guests become read-only. A guest's edit is
    # refused and the guest is put back in step with the host.
    host.send("/quewi/test/showMode", 1)
    time.sleep(1.0)
    b.send("/quewi/cue/2/set/name", "edited while locked")
    time.sleep(2.0)
    check("a locked host ignores a guest's edit", (names(host) or [""])[0] == "after A left")
    check("the guest is put back in step with the host",
          wait_for(lambda: (names(b) or [""])[0] == "after A left", "B resynced"))
    b.send("/quewi/test/grab", os.path.join(shots, "guest-locked.png"))
    host.send("/quewi/test/grab", os.path.join(shots, "host.png"))
    time.sleep(1.0)

    host.send("/quewi/test/showMode", 0)
    time.sleep(1.0)
    b.send("/quewi/cue/2/set/name", "edited after unlock")
    check("after the host unlocks, guest edits work again",
          wait_for(lambda: (names(host) or [""])[0] == "edited after unlock", "edit after unlock"))
    print("screenshots in", shots)

    # A guest's copy never runs cues itself (OSC start on the guest).
    host.send("/quewi/panic")
    time.sleep(0.5)
    b.send("/quewi/cue/start", 6.0)
    time.sleep(1.0)
    v = b.ask("/quewi/query/playingCues", "/quewi/reply/playingCues")
    check("a guest's copy doesn't play cues on the guest", v is not None and json.loads(v[0]) == [])

    # Opening another show on a guest is refused while joined.
    other = os.path.join(tmpdir, "other.quewi")
    b.send("/quewi/workspace/open", other)
    time.sleep(1.0)
    check("a guest can't open another show while joined", names(b) == names(host))

    # A wrong code leaves the joiner's own show untouched (not marked unsaved).
    c = Remote(53614)
    launch(53614, "--collab-join", f"127.0.0.1:{COLLAB_PORT}", "--collab-code", "000000",
           "--collab-name", "Wrong", name="guestC")
    wait_for(lambda: c.ask("/quewi/query/version", "/quewi/reply/version"), "C up")
    time.sleep(2.0)
    wv = c.ask("/quewi/query/workspace", "/quewi/reply/workspace")
    check("a refused join leaves your own show clean",
          wv is not None and json.loads(wv[0]).get("dirty") is False and names(c) != names(host))

    # The host goes away: the guest keeps a copy that plays from the files it fetched.
    # (Same computer: take the host's original away, as if it were elsewhere.)
    removed = False
    try:
        os.remove(wav); removed = True
    except OSError as err:
        print("note: couldn't remove the original (", err, ")")
    procs[0].terminate()
    procs[0].wait(10)
    def b_points_at_cache():
        v = b.ask("/quewi/query/cue", "/quewi/reply/cue", 6.0)
        p = v and json.loads(v[0]).get("filePath", "")
        return p and p != wav and os.path.exists(p) and p
    check("after the host stops, the copy uses the fetched audio",
          wait_for(b_points_at_cache, "B copy file path"))


if __name__ == "__main__":
    ok = True
    try:
        main()
    except AssertionError as e:
        print("FAIL", e)
        ok = False
    finally:
        for p in procs:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(10)
                except subprocess.TimeoutExpired:
                    p.kill()
    failed = [l for l, c in results if not c]
    print(f"{len(results) - len(failed)} passed, {len(failed)} failed")
    sys.exit(0 if ok and not failed else 1)
