"""End-to-end: Fade & Pause / Fade In & Resume over OSC.

Runs a quewi offscreen (no window) with one audio cue played at -96 dB so
nothing is heard. Checks:

  * /quewi/fadePause ramps the voice to silence (level drops below the -96 it
    started at), then pauses it, and the position holds still;
  * the transport query says fadePaused (and paused once the ramp has ended);
  * /quewi/fadeResume resumes it and ramps back to -96, and it plays on;
  * a fade-in pressed halfway through the fade-out cancels the pause;
  * Panic clears the state.

    python tests/e2e/fade_pause.py build/windows-release/quewi.exe
"""
import json, math, os, struct, subprocess, sys, tempfile, time, wave
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import collab_e2e as e

exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/windows-release/quewi.exe")
PORT = 53661
env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QUEWI_OSC_PORT=str(PORT), QUEWI_TEST_HOOKS="1",
           QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"))
env.pop("QUEWI_COLLAB_PORT", None)
tmp = tempfile.mkdtemp(prefix="quewi-fadepause-")
failed = []


def check(label, ok):
    print(("PASS " if ok else "FAIL ") + label, flush=True)
    if not ok:
        failed.append(label)


rate = 22050
wav_path = os.path.join(tmp, "tone.wav")
with wave.open(wav_path, "wb") as w:
    w.setnchannels(2); w.setsampwidth(2); w.setframerate(rate)
    frames = bytearray()
    for i in range(rate * 40):
        s = int(0.2 * 32767 * math.sin(2 * math.pi * 220 * i / rate))
        frames += struct.pack("<hh", s, s)
    w.writeframes(bytes(frames))

p = subprocess.Popen([exe, "--selftest-idle"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    r = e.Remote(PORT)
    e.wait_for(lambda: r.ask("/quewi/query/version", "/quewi/reply/version"), "quewi up")
    r.send("/quewi/cue/add", "audio", 1.0, "Tone")
    time.sleep(0.3)
    r.send("/quewi/cue/1/set/gainDb", -96.0)
    r.send("/quewi/cue/1/set/filePath", wav_path)
    time.sleep(2.0)   # decode

    def voice():
        v = r.ask("/quewi/query/playingCues", "/quewi/reply/playingCues")
        arr = json.loads(v[0]) if v else []
        return arr[0] if arr else None

    def transport():
        v = r.ask("/quewi/query/transport", "/quewi/reply/transport")
        return json.loads(v[0]) if v else None

    r.send("/quewi/cue/start", 1.0)
    v = e.wait_for(lambda: (lambda x: x if x and x["state"] == "playing" else None)(voice()), "playing")
    check(f"plays at -96 dB: {v}", abs(v["gainDb"] + 96.0) < 1.0)
    check("transport starts clear", transport() == {"paused": False, "fadePaused": False})
    time.sleep(1.0)

    # ── fade out and pause ──
    r.send("/quewi/fadePause", 1.0)
    time.sleep(0.2)
    t = transport()
    check(f"fading out counts as fade-paused at once: {t}", t and t["fadePaused"] and not t["paused"])
    v = e.wait_for(lambda: (lambda x: x if x and x["state"] == "paused" else None)(voice()), "paused", timeout=5)
    check(f"level dropped below -96: {v['gainDb']:.1f} dB", v["gainDb"] < -110.0)
    t = transport()
    check(f"paused and fade-paused: {t}", t == {"paused": True, "fadePaused": True})
    pos = v["position"]
    time.sleep(1.2)
    v2 = voice()
    check(f"position held ({pos:.2f} -> {v2['position']:.2f} s)", abs(v2["position"] - pos) < 0.05)
    check("voice stays alive, still paused", v2["state"] == "paused")

    # ── fade back in ──
    r.send("/quewi/fadeResume", 0.8)
    v = e.wait_for(lambda: (lambda x: x if x and x["state"] == "playing" else None)(voice()), "playing again")
    time.sleep(1.2)
    v = voice()
    check(f"back to -96 dB: {v['gainDb']:.1f}", abs(v["gainDb"] + 96.0) < 1.0)
    t = transport()
    check(f"state clear: {t}", t == {"paused": False, "fadePaused": False})
    p1 = v["position"]
    time.sleep(1.0)
    check(f"plays on ({p1:.2f} -> {voice()['position']:.2f} s)", voice()["position"] > p1 + 0.5)

    # ── fade-in halfway through the fade-out cancels the pause ──
    r.send("/quewi/fadePause", 2.0)
    time.sleep(0.5)
    r.send("/quewi/fadeResume", 0.5)
    time.sleep(3.0)
    v = voice()
    check(f"never paused, level restored: {v['state']} {v['gainDb']:.1f} dB",
          v["state"] == "playing" and abs(v["gainDb"] + 96.0) < 1.0)
    check("state clear again", transport() == {"paused": False, "fadePaused": False})

    # ── panic clears it ──
    r.send("/quewi/fadePause", 0.3)
    time.sleep(1.0)
    check("fade-paused before panic", (transport() or {}).get("fadePaused") is True)
    r.send("/quewi/panic")
    time.sleep(0.5)
    check("panic clears fade-pause", transport() == {"paused": False, "fadePaused": False})
finally:
    p.terminate(); p.wait(10)
print("PASS fade pause" if not failed else f"{len(failed)} failure(s)")
sys.exit(1 if failed else 0)
