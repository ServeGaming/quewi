"""End-to-end: a GO button for each cue list, each with its own standby cue.

Runs a quewi offscreen (no window), makes two cue lists, and presses the
transport bar's per-list GO buttons through the test hook /quewi/test/goList
(which clicks the real button):

  * GO on the list that ISN'T on screen fires that list's first cue, then its
    second; the visible list's own standby is untouched;
  * switching to that list keeps its place (it used to snap back to cue 1);
  * two buttons are showing with 2 lists.

    python tests/e2e/per_list_go.py build/windows-release/quewi.exe
"""
import json, os, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import collab_e2e as e

exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/windows-release/quewi.exe")
env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QUEWI_OSC_PORT="53641", QUEWI_TEST_HOOKS="1",
           QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"))
env.pop("QUEWI_COLLAB_PORT", None)
p = subprocess.Popen([exe, "--selftest-idle"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
failed = []


def check(label, ok):
    print(("PASS " if ok else "FAIL ") + label, flush=True)
    if not ok:
        failed.append(label)


try:
    r = e.Remote(53641)
    e.wait_for(lambda: r.ask("/quewi/query/version", "/quewi/reply/version"), "quewi up")
    lists = r.ask("/quewi/query/cueLists", "/quewi/reply/cueLists")
    first = lists[1]
    r.send("/quewi/test/addList", "Act 2")
    time.sleep(0.5)
    for n in (10.0, 11.0):
        r.send("/quewi/cue/add", "memo", n, f"one {int(n)}")
    time.sleep(0.3)
    r.send("/quewi/cueList/select", "Act 2"); time.sleep(0.5)
    for n in (20.0, 21.0, 22.0):
        r.send("/quewi/cue/add", "memo", n, f"two {int(n)}")
    time.sleep(0.3)
    r.send("/quewi/cueList/select", first); time.sleep(0.5)
    r.send("/quewi/test/windowSize", 1440, 900); time.sleep(0.5)

    def go(name):
        v = r.ask("/quewi/test/goList", "/quewi/test/reply/goList", name)
        return [round(x) for x in v] if v else None

    # Act 2 is hidden behind the first list's tab.
    a = go("Act 2")
    check(f"GO Act 2 (not on screen) fires its first cue and stands by on the second: {a}",
          a and a[0] == 20 and a[1] == 21)
    check("two per-list GO buttons are showing", a and a[2] == 2)
    b = go("Act 2")
    check(f"GO Act 2 again fires cue 21, standby 22: {b}", b and b[0] == 21 and b[1] == 22)

    # The list on screen was not touched: its GO still starts at its first cue.
    r.send("/quewi/cueList/select", "Act 2"); time.sleep(0.5)
    r.send("/quewi/cueList/select", first); time.sleep(0.5)
    # Back on Act 2 the playhead is where it was left (22), not cue 20.
    r.send("/quewi/cueList/select", "Act 2"); time.sleep(0.5)
    c = go("Act 2")
    check(f"Act 2 kept its place across tab switches: GO fires 22 ({c})", c and c[0] == 22)
    # Act 2 is now past its end; the other list still has its own first cue.
    r.send("/quewi/cueList/select", first); time.sleep(0.5)
    d = go("Act 2")
    check(f"Act 2 has nothing left: {d}", d and d[0] == -1 and d[1] == -1)
    f = go(first)
    check(f"{first} was untouched: GO fires cue 10 ({f})", f and f[0] == 10 and f[1] == 11)
finally:
    p.terminate(); p.wait(10)
print("PASS per-list GO" if not failed else f"{len(failed)} failure(s)")
sys.exit(1 if failed else 0)
