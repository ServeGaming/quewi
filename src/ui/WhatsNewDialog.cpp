#include "ui/WhatsNewDialog.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QVBoxLayout>

namespace quewi::ui {

namespace {

struct Highlight { const char *title; const char *body; };

// Curated highlights for this release. Written to read like a person wrote
// them — specific, second-person, no filler. Update this list each release.
//
// 1.4.0: Show Recorder, hold-to-fade, active waveforms, guests GO their own cue,
// share some lists, plays on, Inspector fit + New design.
// 1.3.5: shared outputs, computer names, Edit History, per-list GO; Inspector width.
// 1.3.4: collaboration; QLab import; OSC replies from the listening port.
// 1.3.3: GO waits for a loading track; TheatreMix import; key box. 1.3.2: the vamps audit fixes. 1.3.1: vamp edits reach a playing song;
// relink missing files. Then 1.3.0
// (vamps and Advance; trial keys), 1.2.0, 1.1.0, 1.0.3, 1.0.2 and 1.0.1, for
// anyone installing this by hand from an older version.
const Highlight kHighlights[] = {
    { "Record the show",
      "Tools, Record Show records every channel from your console into one "
      "Broadcast WAV on any drive you pick, with timecode, track names and a "
      "marker at every GO. No DAW needed." },
    { "Hold Fade All to pause",
      "Hold Fade All and the music fades out and pauses. Fade In and Resume "
      "blink until you press one, then the music fades back up where it was." },
    { "See the waveform while it plays",
      "Click Waveform on the ACTIVE strip to see each playing track's waveform "
      "with a playhead. Click on it to jump there." },
    { "Guests GO their own cue",
      "On a shared show a guest's GO fires the cue standing by on the guest's "
      "screen. Share only the lists you want, and pick which computer plays "
      "each cue with Plays on." },
    { "The Inspector always fits",
      "Nothing in the Inspector runs off the edge any more, at any width, and "
      "long names can't stretch it. Try View, Inspector Design, New." },
    // ── 1.3.5 ──
    { "Share the outputs",
      "In a shared show the host chooses which computer plays sound, video and "
      "lighting cues. GO stays on the host; each cue plays on its own computer." },
    { "Who's who",
      "Every computer has a name and a colour in the corner. View, Edit History "
      "lists every change with who made it." },
    { "A GO for each cue list",
      "With two or more lists, each gets its own GO button, and each list keeps "
      "its place. Preferences, GO buttons chooses which buttons show." },
    { "The Inspector stays put",
      "It keeps the width you give it instead of shrinking when you pick a cue." },
    { "Work on the show together",
      "During tech, one computer hosts the show (Tools, Host this show) and others "
      "join it with a 6-digit code. Every edit appears on everyone's screen straight "
      "away; the host runs GO and saves. Show Mode makes guests read-only." },
    { "Import a QLab workspace",
      "File, Import QLab workspace turns a .qlab5 into a quewi show: cue lists, "
      "numbers, names, waits, audio with trims and levels, groups, fades and more. "
      "Anything quewi can't do comes in as a memo saying what it was." },
    { "OSC remotes hear back",
      "Replies and updates now come from quewi's OSC port, so iPad remotes that "
      "only listen to that port see what's going on, not just GO." },
    { "GO never skips a track",
      "Press GO on a sound that's still loading and it now plays the moment it's "
      "ready, instead of saying \"still decoding\" and moving on." },
    { "Import a TheatreMix show",
      "The Mix grid's Import TheatreMix file button brings in a .tmix's cues, "
      "DCA assignments, channel names and ensembles." },
    { "Easier key entry",
      "The license key box now types in capitals and adds the dashes for you. "
      "Paste a key with or without the QW, dashes or spaces and it comes out right." },
    { "Vamps and holds, tightened up",
      "A hold at the end of a vamp now waits for the vamp to finish. Advance "
      "in a skip goes past a hold inside it. A vamp at the very top of a song "
      "loops without a click, and seeking back re-arms the holds ahead." },
    { "Devamp reaches video cues and groups",
      "A Devamp cue aimed at a video cue moves its soundtrack on, and one "
      "aimed at a group moves on every song in it. A song fired twice can be "
      "advanced out of both." },
    // ── 1.3.1 ──
    { "Change vamps while the song plays",
      "Delete, move or add a vamp, hold or skip in the editor while its song "
      "is playing and the song follows: a deleted vamp stops looping and the "
      "music plays on. (Before, it kept looping and Advance couldn't reach it.)" },
    { "Show on a new computer? Relink the tracks",
      "Tools → Relink missing files… finds every cue's track by name in a "
      "folder you pick (and the folders inside it), in one go." },
    // ── 1.3.0 ──
    { "Vamps, the way performance tracks do them",
      "Mark vamps, repeats, holds and skips on a song (its editor's new VAMPS "
      "lane). In the show a vamp loops until you press Advance (→), then goes "
      "on at the end of the pass, the next bar, or straight away." },
    { "One button to move the music on",
      "ADVANCE sits beside GO (and in Show Mode) while a song with vamps plays: "
      "it counts down to what's coming and lights up when something's waiting." },
    { "Devamp cues work",
      "A Devamp cue now does Advance for one cue, and ends a looping cue after "
      "its pass." },
    // ── 1.2.0 ──
    { "The whole show in one list",
      "List → Matrix List reads your Eos desk's cue list and runs it alongside "
      "your sound cues, one row per moment. Drag a lighting cue onto the sound "
      "cue it goes with to line them up. Scenes, links and follows show too." },
    { "GO Lights and GO Both",
      "The Matrix List has its own GO Lights for the desk's next cue (with Back "
      "and Stop). GO Both, beside the green GO, fires the next sound cue and the "
      "next lighting cue in one press." },
    { "Record triggers from the desk",
      "In the audio editor, press Record from desk, play the song and run the "
      "desk as you would in the show. Every cue you fire becomes a lighting "
      "trigger at that moment." },
    { "A command menu with a leader key",
      "Ctrl+K searches every command, cue and list. Tap ` (backtick) for a key "
      "menu: ` C A makes an audio cue, ` L D opens the Lighting Desk. GO and "
      "Panic are never in it." },
    { "A safe key, and bigger text",
      "Preferences → Show Mode → Safe key makes GO and Delete need a key held "
      "down. Ctrl+scroll over the cue list makes its text bigger." },
    { "Better on Mac and Linux",
      "MIDI works on Linux; macOS asks for the mic and the network properly, "
      "opens shows from Finder, and the MacBook delete key deletes cues. "
      "Trackpads scroll and zoom smoothly." },
    // ── 1.1.0 ──
    { "Songs that cue the lights",
      "Open a song in the audio editor and use the new Lighting tab: mark a point "
      "or a range and pick what the desk should do: GO, go to a cue, bump a sub on "
      "the beat, fire a macro. Set your desk once in Tools → Lighting Desk… "
      "(ETC Eos, Ion, Nomad, grandMA). No OSC typing needed." },
    { "Beats, in bulk",
      "Give a song its tempo (type it, tap it or Detect it) and Fill with beats "
      "drops a bump on every beat of the chorus. Shift-click or drag to select "
      "many triggers and change them all at once; groups keep a set together." },
    { "A stage manager's Show Mode",
      "Ctrl+Shift+L now shows what's on standby with its notes in big type, "
      "what's coming up, what's playing with time left, a countdown to the next "
      "lighting hit and what the desk is doing, beside a big GO." },
    { "See what the desk is doing",
      "With an Eos, Ion or Nomad, quewi reads the desk's running and next cue back "
      "and shows them in Show Mode and the new View → Lighting panel. It only reads; "
      "it never changes the desk." },
    { "A real video editor",
      "Double-click a video cue: a viewer, an Inspector and a V1/A1 timeline like "
      "Premiere or Resolve. Set In and Out, fade picture and sound, and cut "
      "sections out of the middle with Delete or the Razor (B)." },
    { "Video cues play their sound",
      "A video's soundtrack now runs through quewi's audio engine, with level, "
      "fades and effects. Convert a video cue to an audio cue (and back) when you "
      "only need the sound." },
    { "Talk through the soundboard",
      "Send soundboard pads into a virtual cable that Discord or OBS uses as your "
      "mic, with your real voice mixed in." },
    // ── 1.0.3 ──
    { "In-app updates work now",
      "Install update used to just close quewi: the updater lost track of the "
      "file it had downloaded. Fixed and checked end to end, so from here on, "
      "File → Check for updates… closes quewi, installs, and reopens it." },
    // ── 1.0.2 ──
    { "Effects presets",
      "Open a cue in the audio editor and pick from 28 ready-made chains: "
      "Telephone, Megaphone, Next room, Cathedral, Monster, Chipmunk, Underwater "
      "and more. Save your own from the same Presets menu." },
    { "Four new effects",
      "Distortion, Lo-Fi (bit crusher), Pitch Shift (higher or deeper, same speed) "
      "and Tremolo, which turns into an auto-pan with Stereo up." },
    { "Sound effects straight onto a pad",
      "Right-click an empty soundboard pad → Import from URL… Search, preview, "
      "download, and it lands on the pad, with an option to trim it in the audio "
      "editor straight after." },
    { "Update Render",
      "Once a cue plays a render, re-rendering updates that same file with no "
      "save dialog. Effect-only edits are now saved, and a rendered cue no "
      "longer plays its effects twice." },
    // ── 1.0.1 ──
    { "A key for every pad",
      "Right-click a soundboard pad → Set keybind… On Windows the keys can work "
      "system-wide, so pads fire even while quewi sits behind a game, Discord or "
      "OBS. Pick where they work from the Keys menu on the soundboard." },
    { "DCA GO, from anywhere",
      "A second GO in the transport bar fires the next DCA cue at the console, "
      "without switching to the Mix page." },
    { "One GO, sound and scene",
      "Link a sound cue to a DCA cue in the Inspector and firing either one fires "
      "both. Double-click a DCA cell to tick who's on it." },
    { "Tear off what you need",
      "Drag an Inspector section's title out to float it (on a second monitor, "
      "say). Close it and it docks back where it came from." },
    { "Playback that does what you told it",
      "Fades hold their level, loops wrap cleanly, Fade Out actually fades, and "
      "auto-continue waits for post-wait. Pause is a real pause: press it again "
      "to resume exactly where you were." },
    { "Your desk, only your mics",
      "A DCA GO now touches only the mics in your show and leaves band, playback "
      "and talkback alone. The X32 link notices when the console drops and "
      "reconnects by itself." },
    { "Long tracks, light on memory",
      "A three-hour track used to take about 4 GB of RAM. It now takes about "
      "45 MB." },
    { "Heads up: New MSC cue is now Ctrl+Alt+M",
      "It clashed with the Mix grid's Ctrl+Shift+M, so neither worked. Show Mode "
      "also really locks now: no editing shortcut gets through mid-show." },
    { "Coffee",
      "A new warm theme: View → Theme → Coffee." },
};

} // namespace

WhatsNewDialog::WhatsNewDialog(QWidget *parent) : QDialog(parent)
{
    const auto &tk = Theme::tokens();
    setWindowTitle(tr("What's new"));
    setModal(true);
    setMinimumWidth(560);
    setStyleSheet(QStringLiteral("QDialog{background:%1;}").arg(tk.bgDeep.name()));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Header band ─────────────────────────────────────────────────────
    auto *header = new QWidget(this);
    header->setStyleSheet(QStringLiteral("background:%1;").arg(tk.bgPanel.name()));
    auto *hl = new QHBoxLayout(header);
    hl->setContentsMargins(24, 22, 24, 22);
    hl->setSpacing(16);

    auto *icon = new QLabel(header);
    QPixmap logo(QStringLiteral(":/icons/quewi.png"));
    if (!logo.isNull())
        icon->setPixmap(logo.scaled(48, 48, Qt::KeepAspectRatio,
                                    Qt::SmoothTransformation));
    hl->addWidget(icon, 0, Qt::AlignTop);

    auto *titleCol = new QVBoxLayout();
    titleCol->setSpacing(2);
    auto *title = new QLabel(tr("What's new"), header);
    title->setStyleSheet(QStringLiteral(
        "color:%1; font-size:22px; font-weight:800;").arg(tk.ink100.name()));
    auto *sub = new QLabel(tr("quewi %1").arg(QApplication::applicationVersion()), header);
    sub->setStyleSheet(QStringLiteral(
        "color:%1; font-size:12px; font-weight:700; letter-spacing:0.12em;")
        .arg(tk.accent.name()));
    titleCol->addWidget(title);
    titleCol->addWidget(sub);
    hl->addLayout(titleCol);
    hl->addStretch(1);
    root->addWidget(header);

    auto *rule = new QFrame(this);
    rule->setFixedHeight(2);
    rule->setStyleSheet(QStringLiteral("background:%1;").arg(tk.accent.name()));
    root->addWidget(rule);

    // ── Highlights (scrolls if it overflows) ────────────────────────────
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral(
        "QScrollArea{background:%1;border:none;}").arg(tk.bgDeep.name()));

    auto *body = new QWidget(scroll);
    body->setStyleSheet(QStringLiteral("background:%1;").arg(tk.bgDeep.name()));
    auto *bl = new QVBoxLayout(body);
    bl->setContentsMargins(24, 20, 24, 20);
    bl->setSpacing(18);

    for (const auto &h : kHighlights) {
        auto *row = new QWidget(body);
        auto *rl = new QHBoxLayout(row);
        rl->setContentsMargins(0, 0, 0, 0);
        rl->setSpacing(14);

        auto *bar = new QFrame(row);   // accent tick down the left of each item
        bar->setFixedWidth(3);
        bar->setStyleSheet(QStringLiteral(
            "background:%1; border-radius:1.5px;").arg(tk.accent.name()));
        rl->addWidget(bar);

        auto *col = new QVBoxLayout();
        col->setSpacing(3);
        auto *t = new QLabel(tr(h.title), row);
        t->setStyleSheet(QStringLiteral(
            "color:%1; font-size:15px; font-weight:700;").arg(tk.ink100.name()));
        auto *b = new QLabel(tr(h.body), row);
        b->setWordWrap(true);
        b->setStyleSheet(QStringLiteral(
            "color:%1; font-size:13px;").arg(tk.ink60.name()));
        col->addWidget(t);
        col->addWidget(b);
        rl->addLayout(col, 1);

        bl->addWidget(row);
    }
    bl->addStretch(1);
    scroll->setWidget(body);
    root->addWidget(scroll, 1);

    // ── Footer ──────────────────────────────────────────────────────────
    auto *footer = new QWidget(this);
    footer->setStyleSheet(QStringLiteral("background:%1;").arg(tk.bgPanel.name()));
    auto *fl = new QHBoxLayout(footer);
    fl->setContentsMargins(24, 14, 24, 14);
    fl->setSpacing(12);

    auto *notes = new QLabel(footer);
    notes->setText(QStringLiteral(
        "<a href='https://servegaming.github.io/quewi/about/release-notes/' "
        "style='color:%1; text-decoration:none;'>%2</a>")
        .arg(tk.ink60.name(), tr("Full release notes")));
    notes->setOpenExternalLinks(true);
    notes->setStyleSheet(QStringLiteral("font-size:12px;"));
    fl->addWidget(notes);
    fl->addStretch(1);

    auto *ok = new QPushButton(tr("Got it"), footer);
    ok->setCursor(Qt::PointingHandCursor);
    ok->setDefault(true);
    ok->setStyleSheet(QStringLiteral(
        "QPushButton{background:%1; color:%2; border:none; border-radius:6px;"
        "  padding:8px 24px; font-weight:700;}"
        "QPushButton:hover{background:%3;}")
        .arg(tk.accent.name(), tk.inkOnAccent.name(), tk.accentHover.name()));
    connect(ok, &QPushButton::clicked, this, &QDialog::accept);
    fl->addWidget(ok);
    root->addWidget(footer);

    resize(560, 620);
}

bool WhatsNewDialog::maybeShowForThisVersion(QWidget *parent)
{
    QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
    const QString current   = QApplication::applicationVersion();
    const QString lastShown = s.value(QStringLiteral("ui/whatsNewVersion")).toString();

    // Record the running version no matter what, so the sheet shows at most
    // once per version and never re-pops on the next launch.
    s.setValue(QStringLiteral("ui/whatsNewVersion"), current);

    // Quiet on a first-ever install (nothing recorded yet) and when the
    // version is unchanged — only an actual update pops the sheet.
    if (lastShown.isEmpty() || lastShown == current) return false;

    WhatsNewDialog dlg(parent);
    dlg.exec();
    return true;
}

} // namespace quewi::ui
