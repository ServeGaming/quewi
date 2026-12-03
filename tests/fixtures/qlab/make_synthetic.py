"""Builds tests/fixtures/qlab/synthetic.qlab5 and audio/silence.wav.

A .qlab5 is a binary plist written by NSKeyedArchiver; its "cueLists" value is
NSData holding a second archive. This writes both archives by hand, with the
same object graph shape QLab uses, so the importer is tested without anyone's
real show. Run:  python -I make_synthetic.py   (rewrites both files in place)
"""
import os
import plistlib
import wave

HERE = os.path.dirname(os.path.abspath(__file__))


class Obj:
    """A class instance in the archive: a class name plus its fields."""

    def __init__(self, cls, **fields):
        self.cls, self.fields = cls, fields


class Attr:
    """An NSAttributedString holding `text`."""

    def __init__(self, text):
        self.text = text


class Archiver:
    def __init__(self):
        self.objects = ["$null"]
        self.classes = {}

    def cls(self, name, chain):
        if name not in self.classes:
            self.objects.append({"$classname": name, "$classes": list(chain) + ["NSObject"]})
            self.classes[name] = plistlib.UID(len(self.objects) - 1)
        return self.classes[name]

    def add(self, v):
        """Returns a UID for v, appending its object(s)."""
        if v is None:
            return plistlib.UID(0)
        if isinstance(v, Attr):
            slot = len(self.objects)
            self.objects.append(None)
            c = self.cls("NSAttributedString", ["NSAttributedString"])
            self.objects[slot] = {"$class": c, "NSString": self.add(v.text)}
            return plistlib.UID(slot)
        if isinstance(v, Obj):
            slot = len(self.objects)
            self.objects.append(None)
            d = {"$class": self.cls(v.cls, [v.cls])}
            for k, x in v.fields.items():
                d[k] = self.add(x)
            self.objects[slot] = d
            return plistlib.UID(slot)
        if isinstance(v, dict):
            slot = len(self.objects)
            self.objects.append(None)
            c = self.cls("NSMutableDictionary", ["NSMutableDictionary", "NSDictionary"])
            keys = [self.add(str(k)) for k in v]
            vals = [self.add(x) for x in v.values()]
            self.objects[slot] = {"$class": c, "NS.keys": keys, "NS.objects": vals}
            return plistlib.UID(slot)
        if isinstance(v, list):
            slot = len(self.objects)
            self.objects.append(None)
            c = self.cls("NSMutableArray", ["NSMutableArray", "NSArray"])
            self.objects[slot] = {"$class": c, "NS.objects": [self.add(x) for x in v]}
            return plistlib.UID(slot)
        if isinstance(v, bytes):
            slot = len(self.objects)
            self.objects.append(None)
            c = self.cls("NSMutableData", ["NSMutableData", "NSData"])
            self.objects[slot] = {"$class": c, "NS.data": v}
            return plistlib.UID(slot)
        # str / int / float / bool are stored inline in $objects
        self.objects.append(v)
        return plistlib.UID(len(self.objects) - 1)

    def dump(self, root):
        top = self.add(root)
        return plistlib.dumps(
            {"$archiver": "NSKeyedArchiver", "$version": 100000, "$top": {"root": top}, "$objects": self.objects},
            fmt=plistlib.FMT_BINARY,
        )


def uid(n):
    return "00000000-0000-4000-8000-%012d" % n


def levels(master):
    return Obj("AudioLevelMatrix", rows=1025, columns=1025, entries={
        "0": Obj("AudioLevelKnobs", row=0, column=0, initialLevel=master, trimLevel=1.0, gang=None),
        "7182": Obj("AudioLevelKnobs", row=7, column=7, initialLevel=1.0, trimLevel=1.0, gang=None),
    })


def alias(rel, last):
    return Obj("F53Alias", bookmark=b"\x00bookmark", lastKnownPath=last, relativePath=rel)


def cue(cls, n, number, **kw):
    f = dict(uniqueID=uid(n), number=number, name="", notes="", armed=True, colorName="none",
             preWait=0.0, postWait=0.0, continueMode=0, cueTargetUniqueID=None, fileTarget=None)
    f.update(kw)
    return Obj(cls, **f)


def audio(n, number, rel, **kw):
    f = dict(startTime=0.0, endTime=0.0, lastSeenFileDuration=0.5, infiniteLoop=False, playCount=1,
             rate=1.0, slices=[], levels=levels(1.0),
             fileTarget=alias(rel, "/Users/someone/Show/" + rel) if rel else None)
    f.update(kw)
    return cue("AudioCue", n, number, **f)


def group(n, number, mode, children, **kw):
    return cue("GroupCue", n, number, groupMode=mode, cues=children, **kw)


def build():
    # 1..: first list
    main = [
        audio(1, "1", "audio/silence.wav", notes=Attr("Opening sting"), colorName="red",
              levels=levels(0.501187), startTime=0.1, endTime=0.4, infiniteLoop=True,
              continueMode=1, postWait=2.5, preWait=0.5),
        audio(2, "2", "audio/missing.wav", name="Gone", continueMode=2, playCount=3, endTime=0.5),
        cue("FadeCue", 3, "2.5", duration=4.0, cueTargetUniqueID=uid(1), levels=levels(0.1),
            stopTargetWhenDone=True, doOpacity=False),
        cue("WaitCue", 4, "3", duration=2.0),
        cue("MemoCue", 5, "A1", name="Act One", colorName="blue", notes="Hold for applause"),
        group(6, "4", 3, [audio(7, "4.1", "audio/silence.wav"), cue("MemoCue", 8, "4.2", name="child memo")],
              name="Group"),
        cue("StartCue", 9, "5", cueTargetUniqueID=uid(2)),
        cue("StopCue", 10, "6", cueTargetUniqueID=uid(1)),
        cue("GotoCue", 11, "7", cueTargetUniqueID=uid(5)),
        cue("DevampCue", 12, "8", cueTargetUniqueID=uid(1), devampType=1),
        cue("OSCCue", 13, "9", oscString="{custom}", networkPatchID=uid(900),
            allParameterValues={
                "f53.lastSeenPatchInfo": {"clientStates": [
                    {"host": "192.168.1.10", "port": 3032, "useTcp": False}], "messageType": 1},
                "com.figure53.oscmessage": {"custom": '/eos/cue/1/fire 1 "two words"'}}),
        cue("MIDICue", 14, "10", messageType=1, status=1, channel=3, byte1=60, byte2=100),
        cue("ScriptCue", 15, "11", name="Run script", source='say "hello"'),
        cue("LightCue", 16, "", colorName="green"),
        group(17, "12", 4, [cue("MemoCue", 18, "12.1")], name="Pick one"),
    ]
    backup = [
        audio(20, "1", None),
        cue("TitlesCue", 21, "", titlesAttributedString=Attr("Hello, audience")),
        cue("MIDICue", 22, "2", messageType=2, deviceID=1, commandFormat=1, command=1, qNumber="5", qList="1"),
        cue("MemoCue", 23, "", name="Loose"),
    ]
    lists = Obj("GroupCue", uniqueID=uid(800), number="", name="", groupMode=3, armed=True, colorName="none", cues=[
        group(801, "", 0, main, name="Main Cue List"),
        group(802, "", 0, backup, name="Backup"),
    ])
    inner = Archiver().dump(lists)
    root = {"workspaceName": "Synthetic Show", "QLabShortVersionString": "5.6.5", "totalCues": 22,
            "uniqueID": uid(1000), "settings": {}, "cueLists": inner}
    return Archiver().dump(root)


def make_wav(path):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(1)
        w.setframerate(8000)
        w.writeframes(bytes([128]) * 4000)   # half a second of silence


if __name__ == "__main__":
    os.makedirs(os.path.join(HERE, "audio"), exist_ok=True)
    make_wav(os.path.join(HERE, "audio", "silence.wav"))
    with open(os.path.join(HERE, "synthetic.qlab5"), "wb") as f:
        f.write(build())
    # A QLab-shaped workspace whose cue list container is empty.
    empty = Archiver().dump(Obj("GroupCue", uniqueID=uid(1), cues=[]))
    with open(os.path.join(HERE, "no_lists.qlab5"), "wb") as f:
        f.write(Archiver().dump({"workspaceName": "Empty", "cueLists": empty}))
    # A valid binary plist that is not a QLab workspace.
    with open(os.path.join(HERE, "plain.plist"), "wb") as f:
        f.write(plistlib.dumps({"hello": "world", "n": [1, 2, 3]}, fmt=plistlib.FMT_BINARY))
    print("wrote synthetic.qlab5, no_lists.qlab5, plain.plist and audio/silence.wav")
