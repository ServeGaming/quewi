#include <QTest>
#include <QApplication>
#include <QAbstractItemModel>
#include <QBrush>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QHash>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QSignalSpy>
#include <QStatusBar>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidget>

#include "collab/CollabTypes.h"
#include "ui/CollabDialog.h"
#include "ui/CollabPanel.h"
#include "ui/HistoryPanel.h"
#include "ui/NameChip.h"
#include "ui/RolesEditor.h"
#include "ui/PlaysOnPicker.h"
#include "ui/ShareListsEditor.h"
#include "ui/Theme.h"

using namespace quewi;

// The collaboration UI on plain data: the Host / Join dialog and the docked
// Collaboration panel. No network here — the widgets take setters and report
// what the user asked for through signals, and that contract is what this
// pins down.
class CollabUiTests : public QObject {
    Q_OBJECT

    template <class T>
    static T *child(QWidget &w, const char *name)
    {
        return w.findChild<T *>(QString::fromLatin1(name));
    }

    static collab::Person person(const char *uuid, const QString &name, bool host = false,
                                 const QUuid &cue = {})
    {
        collab::Person p;
        p.id = QUuid::fromString(QLatin1String(uuid));
        p.name = name;
        p.host = host;
        p.cue = cue;
        return p;
    }

    static collab::DiscoveredHost found(const QString &name, const QString &show, const QString &ip,
                                        quint16 port)
    {
        collab::DiscoveredHost h;
        h.name = name;
        h.show = show;
        h.address = QHostAddress(ip);
        h.port = port;
        return h;
    }

    static constexpr const char *kHost = "{11111111-1111-4111-8111-111111111111}";
    static constexpr const char *kSam  = "{22222222-2222-4222-8222-222222222222}";
    static constexpr const char *kPriya = "{33333333-3333-4333-8333-333333333333}";

    static QUuid id(const char *uuid) { return QUuid::fromString(QLatin1String(uuid)); }

    static ui::HistoryRow edit(const char *who, const QString &name, const QString &text,
                               const QUuid &cue = QUuid::createUuid(), int minutesAgo = 0)
    {
        ui::HistoryRow r;
        r.when = QDateTime::currentDateTime().addSecs(-60 * minutesAgo);
        r.whoId = id(who);
        r.whoName = name;
        r.cueId = cue;
        r.text = text;
        return r;
    }

    static QStringList shownEdits(QWidget &panel)
    {
        QStringList out;
        const QAbstractItemModel *m = child<QListView>(panel, "historyView")->model();
        for (int i = 0; i < m->rowCount(); ++i) out << m->index(i, 0).data().toString();
        return out;
    }

    static QVector<ui::RolesEditor::Machine> crew(bool samHere = true, bool priyaHere = false)
    {
        return {{id(kHost), QStringLiteral("Brave Otter"), true, true},
                {id(kSam), QStringLiteral("Velvet Heron"), samHere, false},
                {id(kPriya), QStringLiteral("Quiet Lynx"), priyaHere, false}};
    }

private slots:
    // ── Host mode ────────────────────────────────────────────────────
    void hostShowsCodeAddressAndPeople()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Host);
        QCOMPARE(dlg.mode(), ui::CollabDialog::Mode::Host);

        dlg.setCode(QStringLiteral("482913"));
        dlg.setAddressLine(QStringLiteral("Booth-PC · port 53560"));
        QCOMPARE(dlg.code(), QStringLiteral("482913"));
        // Shown in two groups, digits intact and in order.
        QString shown = child<QLabel>(dlg, "collabCode")->text();
        QString digits;
        for (const QChar c : shown) if (c.isDigit()) digits += c;
        QCOMPARE(digits, QStringLiteral("482913"));
        QVERIFY(shown != digits);
        QCOMPARE(child<QLabel>(dlg, "collabAddressLine")->text(), QStringLiteral("Booth-PC · port 53560"));
        QVERIFY(!child<QLabel>(dlg, "collabExplain")->text().isEmpty());

        // People: the guests, not this computer.
        auto *people = child<QListWidget>(dlg, "collabPeople");
        dlg.setRunning(true);
        QVERIFY(people->isHidden());
        QVERIFY(!child<QLabel>(dlg, "collabPeopleEmpty")->isHidden());
        dlg.setPeople({person(kHost, QStringLiteral("Booth-PC"), true),
                       person(kSam, QStringLiteral("Sam")),
                       person(kPriya, QStringLiteral("Priya"))});
        QCOMPARE(people->count(), 2);
        QCOMPARE(people->item(0)->text(), QStringLiteral("Sam"));
        QCOMPARE(people->item(1)->text(), QStringLiteral("Priya"));
        QVERIFY(!people->isHidden());
        QVERIFY(child<QLabel>(dlg, "collabPeopleEmpty")->isHidden());
        dlg.setPeople({});
        QCOMPARE(people->count(), 0);
        QVERIFY(people->isHidden());
    }

    void hostStartStopSwitchTheView()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Host);
        auto *start = child<QPushButton>(dlg, "collabStart");
        auto *stop = child<QPushButton>(dlg, "collabStop");
        auto *card = child<QWidget>(dlg, "collabCodeCard");
        QSignalSpy started(&dlg, &ui::CollabDialog::startRequested);
        QSignalSpy stopped(&dlg, &ui::CollabDialog::stopRequested);

        // Not hosting: no code to show, Start is the button.
        QVERIFY(!dlg.isRunning());
        QVERIFY(card->isHidden());
        QVERIFY(!start->isHidden());
        QVERIFY(stop->isHidden());
        start->click();
        QCOMPARE(started.count(), 1);
        QCOMPARE(stopped.count(), 0);

        // Waiting on the port: Start can't be pressed twice.
        dlg.setBusy(true);
        QVERIFY(!start->isEnabled());
        start->click();
        QCOMPARE(started.count(), 1);

        dlg.setRunning(true);
        QVERIFY(dlg.isRunning());
        QVERIFY(!dlg.isBusy());
        QVERIFY(!card->isHidden());
        QVERIFY(start->isHidden());
        QVERIFY(!stop->isHidden());
        stop->click();
        QCOMPARE(stopped.count(), 1);

        dlg.setRunning(false);
        QVERIFY(card->isHidden());
        QVERIFY(!start->isHidden());
        QVERIFY(start->isEnabled());
    }

    void hostTogglesEmitOnlyForTheUser()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Host);
        auto *edit = child<QCheckBox>(dlg, "collabAllowEdit");
        auto *go = child<QCheckBox>(dlg, "collabAllowGo");
        QSignalSpy editSpy(&dlg, &ui::CollabDialog::allowEditChanged);
        QSignalSpy goSpy(&dlg, &ui::CollabDialog::allowGoChanged);

        // Defaults match HostState's: edit on, GO off.
        QCOMPARE(dlg.allowEdit(), collab::HostState{}.allowEdit);
        QCOMPARE(dlg.allowGo(), collab::HostState{}.allowGo);

        // Setters show the state and stay quiet.
        dlg.setAllowEdit(false);
        dlg.setAllowGo(true);
        QVERIFY(!edit->isChecked());
        QVERIFY(go->isChecked());
        QVERIFY(!dlg.allowEdit());
        QVERIFY(dlg.allowGo());
        QCOMPARE(editSpy.count(), 0);
        QCOMPARE(goSpy.count(), 0);

        // The user's clicks are reported, with the new value.
        edit->click();
        QCOMPARE(editSpy.count(), 1);
        QCOMPARE(editSpy.last().at(0).toBool(), true);
        go->click();
        QCOMPARE(goSpy.count(), 1);
        QCOMPARE(goSpy.last().at(0).toBool(), false);
        QCOMPARE(editSpy.count(), 1);
    }

    void hostStatusLine()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Host);
        auto *status = child<QLabel>(dlg, "collabStatus");
        QVERIFY(status->isHidden());
        dlg.setStatus(QStringLiteral("Couldn't start hosting: the port is in use."), true);
        QVERIFY(!status->isHidden());
        QCOMPARE(status->text(), QStringLiteral("Couldn't start hosting: the port is in use."));
        QVERIFY(status->property("error").toBool());
        dlg.setStatus(QString());
        QVERIFY(status->isHidden());
    }

    // ── Join mode ────────────────────────────────────────────────────
    void joinNameAndHosts()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Join);
        QCOMPARE(dlg.mode(), ui::CollabDialog::Mode::Join);
        dlg.setMyName(QStringLiteral("  Sam  "));
        QCOMPARE(dlg.myName(), QStringLiteral("Sam"));
        QCOMPARE(child<QLineEdit>(dlg, "collabName")->text(), QStringLiteral("Sam"));

        auto *hosts = child<QListWidget>(dlg, "collabHosts");
        auto *empty = child<QLabel>(dlg, "collabHostsEmpty");
        QVERIFY(hosts->isHidden());
        QVERIFY(!empty->isHidden());

        dlg.setHosts({found(QStringLiteral("Booth-PC"), QStringLiteral("Into the Woods"),
                            QStringLiteral("192.168.1.20"), 53560),
                      found(QStringLiteral("Sam's MacBook"), QStringLiteral("Rehearsal"),
                            QStringLiteral("192.168.1.31"), 53562)});
        QCOMPARE(hosts->count(), 2);
        QVERIFY(!hosts->isHidden());
        QVERIFY(empty->isHidden());
        const auto names = hosts->findChildren<QLabel *>(QStringLiteral("collabHostName"));
        const auto details = hosts->findChildren<QLabel *>(QStringLiteral("collabHostDetail"));
        QCOMPARE(names.size(), 2);
        QCOMPARE(names[0]->text(), QStringLiteral("Booth-PC"));
        QVERIFY(details[0]->text().contains(QStringLiteral("Into the Woods")));
        QVERIFY(details[0]->text().contains(QStringLiteral("192.168.1.20")));
        QCOMPARE(names[1]->text(), QStringLiteral("Sam's MacBook"));
        QVERIFY(details[1]->text().contains(QStringLiteral("Rehearsal")));
        // Two shows: quewi doesn't guess which.
        QVERIFY(!hosts->currentItem());
        QVERIFY(child<QLineEdit>(dlg, "collabAddress")->text().isEmpty());

        dlg.setHosts({});
        QCOMPARE(hosts->count(), 0);
        QVERIFY(hosts->isHidden());
    }

    void joinPickedHostEmitsItsAddressAndPort()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Join);
        QSignalSpy join(&dlg, &ui::CollabDialog::joinRequested);
        dlg.setMyName(QStringLiteral("Sam"));
        const QVector<collab::DiscoveredHost> two{
            found(QStringLiteral("Booth-PC"), QStringLiteral("Into the Woods"), QStringLiteral("192.168.1.20"), 53560),
            found(QStringLiteral("Other"), QStringLiteral("Rehearsal"), QStringLiteral("192.168.1.31"), 53562)};
        dlg.setHosts(two);
        auto *hosts = child<QListWidget>(dlg, "collabHosts");
        hosts->setCurrentRow(1);
        QCOMPARE(child<QLineEdit>(dlg, "collabAddress")->text(), QStringLiteral("192.168.1.31:53562"));

        // The beacon list refreshes every second: the pick survives, even
        // when the order changes.
        dlg.setHosts({two[1], two[0]});
        QVERIFY(hosts->currentItem());
        QCOMPARE(hosts->currentRow(), 0);

        child<QLineEdit>(dlg, "collabCodeEdit")->setText(QStringLiteral("482913"));
        child<QPushButton>(dlg, "collabJoin")->click();
        QCOMPARE(join.count(), 1);
        QCOMPARE(join[0][0].toString(), QStringLiteral("192.168.1.31"));
        QCOMPARE(join[0][1].toUInt(), 53562u);
        QCOMPARE(join[0][2].toString(), QStringLiteral("Sam"));
        QCOMPARE(join[0][3].toString(), QStringLiteral("482913"));
    }

    void joinOnlyHostIsPickedForYou()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Join);
        dlg.setHosts({found(QStringLiteral("Booth-PC"), QStringLiteral("Into the Woods"),
                            QStringLiteral("192.168.1.20"), 53560)});
        QCOMPARE(child<QListWidget>(dlg, "collabHosts")->currentRow(), 0);
        QCOMPARE(child<QLineEdit>(dlg, "collabAddress")->text(), QStringLiteral("192.168.1.20:53560"));

        // But never over something the user typed.
        ui::CollabDialog typed(ui::CollabDialog::Mode::Join);
        auto *address = child<QLineEdit>(typed, "collabAddress");
        QTest::keyClicks(address, QStringLiteral("booth"));
        typed.setHosts({found(QStringLiteral("Booth-PC"), QStringLiteral("Into the Woods"),
                              QStringLiteral("192.168.1.20"), 53560)});
        QCOMPARE(address->text(), QStringLiteral("booth"));
        QVERIFY(!child<QListWidget>(typed, "collabHosts")->currentItem());
    }

    void joinManualAddress_data()
    {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<bool>("ok");
        QTest::addColumn<QString>("host");
        QTest::addColumn<uint>("port");
        QTest::newRow("ip") << "192.168.1.20" << true << "192.168.1.20" << 0u;
        QTest::newRow("ip:port") << "192.168.1.20:53561" << true << "192.168.1.20" << 53561u;
        QTest::newRow("name") << "booth-pc" << true << "booth-pc" << 0u;
        QTest::newRow("name:port, spaces") << "  booth-pc.local:53570 " << true << "booth-pc.local" << 53570u;
        QTest::newRow("bare ipv6") << "fe80::1" << true << "fe80::1" << 0u;
        QTest::newRow("[ipv6]:port") << "[fe80::1]:53561" << true << "fe80::1" << 53561u;
        QTest::newRow("[ipv6]") << "[fe80::1]" << true << "fe80::1" << 0u;
        QTest::newRow("empty") << "   " << false << "" << 0u;
        QTest::newRow("port not a number") << "booth-pc:abc" << false << "" << 0u;
        QTest::newRow("port zero") << "booth-pc:0" << false << "" << 0u;
        QTest::newRow("port too big") << "booth-pc:70000" << false << "" << 0u;
        QTest::newRow("no host") << ":53561" << false << "" << 0u;
        QTest::newRow("two words") << "booth pc" << false << "" << 0u;
    }
    void joinManualAddress()
    {
        QFETCH(QString, typed);
        QFETCH(bool, ok);
        QFETCH(QString, host);
        QFETCH(uint, port);

        ui::CollabDialog dlg(ui::CollabDialog::Mode::Join);
        QSignalSpy join(&dlg, &ui::CollabDialog::joinRequested);
        dlg.setMyName(QStringLiteral("Sam"));
        auto *address = child<QLineEdit>(dlg, "collabAddress");
        QTest::keyClicks(address, typed);
        child<QLineEdit>(dlg, "collabCodeEdit")->setText(QStringLiteral("004200"));
        child<QPushButton>(dlg, "collabJoin")->click();

        auto *status = child<QLabel>(dlg, "collabStatus");
        if (!ok) {
            QCOMPARE(join.count(), 0);
            QVERIFY(status->property("error").toBool());
            QVERIFY(!status->text().isEmpty());
            return;
        }
        QCOMPARE(join.count(), 1);
        QCOMPARE(join[0][0].toString(), host);
        QCOMPARE(join[0][1].toUInt(), port);
        QCOMPARE(join[0][2].toString(), QStringLiteral("Sam"));
        QCOMPARE(join[0][3].toString(), QStringLiteral("004200"));   // leading zeros kept
        QVERIFY(!status->property("error").toBool());
    }

    void joinTypedAddressBeatsThePick()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Join);
        QSignalSpy join(&dlg, &ui::CollabDialog::joinRequested);
        dlg.setMyName(QStringLiteral("Sam"));
        dlg.setHosts({found(QStringLiteral("Booth-PC"), QStringLiteral("Into the Woods"),
                            QStringLiteral("192.168.1.20"), 53560)});
        auto *address = child<QLineEdit>(dlg, "collabAddress");
        address->selectAll();
        QTest::keyClicks(address, QStringLiteral("10.0.0.7:53999"));
        QVERIFY(!child<QListWidget>(dlg, "collabHosts")->currentItem());
        child<QLineEdit>(dlg, "collabCodeEdit")->setText(QStringLiteral("123456"));
        QTest::keyClick(address, Qt::Key_Return);       // Enter joins too
        QCOMPARE(join.count(), 1);
        QCOMPARE(join[0][0].toString(), QStringLiteral("10.0.0.7"));
        QCOMPARE(join[0][1].toUInt(), 53999u);
    }

    void joinCodeMustBeSixDigits()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Join);
        QSignalSpy join(&dlg, &ui::CollabDialog::joinRequested);
        dlg.setMyName(QStringLiteral("Sam"));
        auto *address = child<QLineEdit>(dlg, "collabAddress");
        auto *code = child<QLineEdit>(dlg, "collabCodeEdit");
        auto *button = child<QPushButton>(dlg, "collabJoin");
        auto *status = child<QLabel>(dlg, "collabStatus");
        QTest::keyClicks(address, QStringLiteral("booth-pc"));

        // Nothing, then too short: no join, and the line says why.
        button->click();
        QCOMPARE(join.count(), 0);
        QVERIFY(status->property("error").toBool());
        QTest::keyClicks(code, QStringLiteral("48291"));
        QVERIFY(!status->property("error").toBool());   // typing clears the complaint
        button->click();
        QCOMPARE(join.count(), 0);
        QVERIFY(status->text().contains(QStringLiteral("6 digits")));

        // Letters and punctuation never get in; a seventh digit doesn't either.
        code->clear();
        QTest::keyClicks(code, QStringLiteral("4a8-2 9x1!37"));
        QCOMPARE(code->text(), QStringLiteral("482913"));
        // Pasted the way the host shows it.
        code->setText(QStringLiteral("482 913"));
        QCOMPARE(code->text(), QStringLiteral("482913"));

        button->click();
        QCOMPARE(join.count(), 1);
        QCOMPARE(join[0][3].toString(), QStringLiteral("482913"));
    }

    void joinNeedsANameAndAnAddress()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Join);
        QSignalSpy join(&dlg, &ui::CollabDialog::joinRequested);
        auto *button = child<QPushButton>(dlg, "collabJoin");
        auto *status = child<QLabel>(dlg, "collabStatus");
        child<QLineEdit>(dlg, "collabCodeEdit")->setText(QStringLiteral("482913"));

        button->click();                                   // no name
        QCOMPARE(join.count(), 0);
        QVERIFY(status->text().contains(QStringLiteral("name")));
        dlg.setMyName(QStringLiteral("Sam"));
        button->click();                                   // no address, nothing picked
        QCOMPARE(join.count(), 0);
        QVERIFY(status->text().contains(QStringLiteral("address")));
    }

    void joinStatusAndBusy()
    {
        ui::CollabDialog dlg(ui::CollabDialog::Mode::Join);
        QSignalSpy join(&dlg, &ui::CollabDialog::joinRequested);
        dlg.setMyName(QStringLiteral("Sam"));
        auto *address = child<QLineEdit>(dlg, "collabAddress");
        auto *button = child<QPushButton>(dlg, "collabJoin");
        auto *status = child<QLabel>(dlg, "collabStatus");
        QTest::keyClicks(address, QStringLiteral("booth-pc"));
        child<QLineEdit>(dlg, "collabCodeEdit")->setText(QStringLiteral("482913"));

        dlg.setStatus(QStringLiteral("Connecting…"), false);
        QCOMPARE(status->text(), QStringLiteral("Connecting…"));
        QVERIFY(!status->property("error").toBool());
        dlg.setBusy(true);
        QVERIFY(dlg.isBusy());
        QVERIFY(!button->isEnabled());
        QVERIFY(!address->isEnabled());
        QVERIFY(!child<QLineEdit>(dlg, "collabName")->isEnabled());
        QVERIFY(!child<QLineEdit>(dlg, "collabCodeEdit")->isEnabled());
        QVERIFY(child<QPushButton>(dlg, "collabCancel")->isEnabled());   // can always back out
        button->click();
        QCOMPARE(join.count(), 0);

        dlg.setBusy(false);
        dlg.setStatus(QStringLiteral("Wrong code"), true);
        QVERIFY(button->isEnabled());
        QVERIFY(address->isEnabled());
        QCOMPARE(status->text(), QStringLiteral("Wrong code"));
        QVERIFY(status->property("error").toBool());
        button->click();
        QCOMPARE(join.count(), 1);
    }

    // ── Panel ────────────────────────────────────────────────────────
    void colorIsStablePerPerson()
    {
        const QUuid sam = QUuid::fromString(QLatin1String(kSam));
        const QUuid priya = QUuid::fromString(QLatin1String(kPriya));
        const QUuid host = QUuid::fromString(QLatin1String(kHost));
        QCOMPARE(ui::CollabPanel::colorFor(sam), ui::CollabPanel::colorFor(sam));
        QCOMPARE(ui::CollabPanel::colorFor(sam), ui::CollabPanel::colorFor(QUuid::fromString(QLatin1String(kSam))));
        QVERIFY(ui::CollabPanel::colorFor(sam) != ui::CollabPanel::colorFor(priya));
        QVERIFY(ui::CollabPanel::colorFor(sam) != ui::CollabPanel::colorFor(host));
        QVERIFY(ui::CollabPanel::colorFor(priya) != ui::CollabPanel::colorFor(host));
        QVERIFY(ui::CollabPanel::colorFor(sam).isValid());
        QVERIFY(ui::CollabPanel::colorFor(QUuid()).isValid());

        // Pinned: the colour comes from the id alone, so every computer in
        // the session shows the same one. If this changes, people change
        // colour between versions.
        QCOMPARE(ui::CollabPanel::colorFor(sam).name(), QStringLiteral("#7ebfcc"));

        // Readable as a dot on a dark row, and spread out: 200 random people
        // land on a good number of different colours.
        QHash<QRgb, int> seen;
        for (int i = 0; i < 200; ++i) {
            const QColor c = ui::CollabPanel::colorFor(QUuid::createUuid());
            QVERIFY(c.lightness() >= 120);
            ++seen[c.rgb()];
        }
        QVERIFY2(seen.size() >= 50, qPrintable(QString::number(seen.size())));
    }

    void panelShowsSessionPeopleAndTheirCues()
    {
        ui::CollabPanel panel;
        panel.setSessionLine(QStringLiteral("Hosting · code 482913"));
        QCOMPARE(child<QLabel>(panel, "collabSession")->text(), QStringLiteral("Hosting · code 482913"));

        const QUuid thunder = QUuid::createUuid();
        const QUuid gone = QUuid::createUuid();
        const auto cueLabel = [&](const QUuid &id) {
            return id == thunder ? QStringLiteral("12 · Thunder") : QString();
        };
        // Given guest-first; the host is listed first anyway.
        panel.setPeople({person(kSam, QStringLiteral("Sam"), false, thunder),
                         person(kPriya, QStringLiteral("Priya"), false, gone),
                         person(kHost, QStringLiteral("Booth-PC"), true)},
                        cueLabel);

        const auto rows = panel.findChildren<QWidget *>(QStringLiteral("collabPersonRow"));
        QCOMPARE(rows.size(), 3);
        const auto names = panel.findChildren<QLabel *>(QStringLiteral("collabPersonName"));
        QCOMPARE(names.size(), 3);
        QCOMPARE(names[0]->text(), QStringLiteral("Booth-PC"));
        QCOMPARE(names[1]->text(), QStringLiteral("Sam"));
        QCOMPARE(names[2]->text(), QStringLiteral("Priya"));
        QCOMPARE(panel.findChildren<QLabel *>(QStringLiteral("collabPersonHost")).size(), 1);
        QVERIFY(rows[0]->findChild<QLabel *>(QStringLiteral("collabPersonHost")));

        // Sam is on a cue; Priya's cue isn't known here and the host has none.
        const auto cues = panel.findChildren<QLabel *>(QStringLiteral("collabPersonCue"));
        QCOMPARE(cues.size(), 1);
        QCOMPARE(cues[0]->text(), QStringLiteral("12 · Thunder"));
        QCOMPARE(cues[0]->parentWidget(), rows[1]);

        // Each dot is that person's colour.
        const QUuid sam = QUuid::fromString(QLatin1String(kSam));
        QCOMPARE(rows[1]->property("personId").toUuid(), sam);
        QCOMPARE(rows[1]->findChild<QLabel *>(QStringLiteral("collabPersonDot"))->property("dotColor").value<QColor>(),
                 ui::CollabPanel::colorFor(sam));

        // A new list replaces the old one; no label function is fine.
        panel.setPeople({person(kHost, QStringLiteral("Booth-PC"), true)}, {});
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(panel.findChildren<QWidget *>(QStringLiteral("collabPersonRow")).size(), 1);
    }

    void panelHostStateAndReadOnlyBanner()
    {
        ui::CollabPanel panel;
        auto *banner = child<QLabel>(panel, "collabReadOnly");
        auto *block = child<QWidget>(panel, "collabHostBlock");
        auto *standby = child<QLabel>(panel, "collabStandby");
        auto *playing = child<QWidget>(panel, "collabPlaying");
        const auto playingLines = [&] {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QStringList out;
            for (QLabel *l : playing->findChildren<QLabel *>(QStringLiteral("collabPlayingLine"))) out << l->text();
            return out;
        };
        auto *goNote = child<QLabel>(panel, "collabGoNote");

        // Hosting (or nothing yet): no host block, no banner.
        QVERIFY(banner->isHidden());
        QVERIFY(block->isHidden());
        QVERIFY(!panel.isReadOnly());

        const QUuid thunder = QUuid::createUuid(), rain = QUuid::createUuid();
        const auto cueLabel = [&](const QUuid &id) {
            return id == thunder ? QStringLiteral("12 · Thunder") : id == rain ? QStringLiteral("11 · Rain") : QString();
        };

        collab::HostState s;                     // defaults: can edit, not locked, no GO
        s.standby = thunder;
        s.playing = {rain};
        panel.setHostState(s, cueLabel);
        QVERIFY(!block->isHidden());
        QCOMPARE(standby->text(), QStringLiteral("12 · Thunder"));
        QCOMPARE(playingLines(), QStringList{QStringLiteral("11 · Rain")});
        QVERIFY(banner->isHidden());
        QVERIFY(!panel.isReadOnly());
        QVERIFY(goNote->isHidden());

        // The host turns editing off → banner.
        s.allowEdit = false;
        panel.setHostState(s, cueLabel);
        QVERIFY(!banner->isHidden());
        QVERIFY(panel.isReadOnly());
        QVERIFY(banner->text().contains(QStringLiteral("Read-only")));
        const QString offText = banner->text();

        // Back on → gone.
        s.allowEdit = true;
        panel.setHostState(s, cueLabel);
        QVERIFY(banner->isHidden());
        QVERIFY(!panel.isReadOnly());

        // Show Mode lock → banner, and it says it's the lock.
        s.locked = true;
        panel.setHostState(s, cueLabel);
        QVERIFY(!banner->isHidden());
        QVERIFY(panel.isReadOnly());
        QVERIFY(banner->text().contains(QStringLiteral("Show Mode")));
        QVERIFY(banner->text() != offText);
        s.locked = false;

        // Nothing standing by, nothing playing: said plainly, not left blank.
        s.standby = {};
        s.playing.clear();
        s.allowGo = true;
        panel.setHostState(s, cueLabel);
        QVERIFY(banner->isHidden());
        QVERIFY(!standby->text().isEmpty());
        QCOMPARE(playingLines().size(), 1);
        QVERIFY(!playingLines().first().isEmpty());
        QCOMPARE(playing->property("playingCount").toInt(), 0);
        QVERIFY(!goNote->isHidden());

        // A lot playing: a few lines and a count, not a wall.
        for (int i = 0; i < 7; ++i) s.playing << rain;
        panel.setHostState(s, cueLabel);
        QCOMPARE(playing->property("playingCount").toInt(), 7);
        QCOMPARE(playingLines().size(), 5);
        QVERIFY(playingLines().last().contains(QStringLiteral("3 more")));

        // Leaving: the guest-only parts go away again.
        s.locked = true;
        panel.setHostState(s, cueLabel);
        panel.clearHostState();
        QVERIFY(banner->isHidden());
        QVERIFY(block->isHidden());
        QVERIFY(!panel.isReadOnly());
    }

    void panelLeaveButton()
    {
        ui::CollabPanel panel;
        auto *leave = child<QPushButton>(panel, "collabLeave");
        QSignalSpy spy(&panel, &ui::CollabPanel::leaveRequested);
        QCOMPARE(leave->text(), QStringLiteral("Leave"));
        panel.setLeaveText(QStringLiteral("Stop hosting"));
        QCOMPARE(leave->text(), QStringLiteral("Stop hosting"));
        leave->click();
        QCOMPARE(spy.count(), 1);
    }

    // ── Edit History ─────────────────────────────────────────────────
    void historyNewestOnTop()
    {
        ui::HistoryPanel panel;
        auto *empty = child<QLabel>(panel, "historyEmpty");
        auto *view = child<QListView>(panel, "historyView");
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QCOMPARE(panel.rowCount(), 0);
        QVERIFY(empty->isVisible());
        QVERIFY(!view->isVisible());
        QCOMPARE(empty->text(), QStringLiteral("No edits yet. Changes made on this computer — and by anyone in "
                                               "a shared session — appear here."));

        panel.appendRow(edit(kHost, QStringLiteral("Brave Otter"), QStringLiteral("Added cue 14 Rain")));
        QVERIFY(view->isVisible());
        QVERIFY(!empty->isVisible());
        panel.appendRow(edit(kSam, QStringLiteral("Velvet Heron"), QStringLiteral("Renamed cue 12 to Storm")));
        panel.appendRow(edit(kHost, QStringLiteral("Brave Otter"), QStringLiteral("Changed the mix channels"), {}));
        QCOMPARE(panel.rowCount(), 3);
        QCOMPARE(panel.shownCount(), 3);
        QCOMPARE(shownEdits(panel), (QStringList{QStringLiteral("Changed the mix channels"),
                                                 QStringLiteral("Renamed cue 12 to Storm"),
                                                 QStringLiteral("Added cue 14 Rain")}));

        // setRows takes them in the order they happened; the newest is on top.
        panel.setRows({edit(kSam, QStringLiteral("Velvet Heron"), QStringLiteral("first"), {}, 5),
                       edit(kSam, QStringLiteral("Velvet Heron"), QStringLiteral("second"), {}, 1)});
        QCOMPARE(shownEdits(panel), (QStringList{QStringLiteral("second"), QStringLiteral("first")}));

        panel.clear();
        QCOMPARE(panel.rowCount(), 0);
        QVERIFY(empty->isVisible());
    }

    void historyFilterAndSearch()
    {
        ui::HistoryPanel panel;
        auto *who = child<QComboBox>(panel, "historyPerson");
        auto *search = child<QLineEdit>(panel, "historySearch");
        auto *empty = child<QLabel>(panel, "historyEmpty");
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QCOMPARE(who->count(), 1);
        QCOMPARE(who->itemText(0), QStringLiteral("Everyone"));

        panel.appendRow(edit(kHost, QStringLiteral("Brave Otter"), QStringLiteral("Added cue 14 Rain")));
        panel.appendRow(edit(kSam, QStringLiteral("Velvet Heron"), QStringLiteral("Renamed cue 12 to Storm")));
        panel.appendRow(edit(kHost, QStringLiteral("Brave Otter"), QStringLiteral("Changed gain on cue 12 Thunder")));
        panel.appendRow(edit(kSam, QStringLiteral("Velvet Heron"), QStringLiteral("Moved cue 3")));

        // Everyone, then each person seen, with their dot.
        QCOMPARE(who->count(), 3);
        QCOMPARE(who->itemText(1), QStringLiteral("Brave Otter"));
        QCOMPARE(who->itemText(2), QStringLiteral("Velvet Heron"));
        QCOMPARE(who->itemData(2).toUuid(), id(kSam));
        QVERIFY(!who->itemIcon(1).isNull());

        who->setCurrentIndex(2);
        QCOMPARE(panel.personFilter(), id(kSam));
        QCOMPARE(shownEdits(panel), (QStringList{QStringLiteral("Moved cue 3"),
                                                 QStringLiteral("Renamed cue 12 to Storm")}));
        // New edits obey the filter as they arrive.
        panel.appendRow(edit(kHost, QStringLiteral("Brave Otter"), QStringLiteral("Removed cue 9")));
        QCOMPARE(panel.shownCount(), 2);
        panel.appendRow(edit(kSam, QStringLiteral("Velvet Heron"), QStringLiteral("Added cue 15 Wind")));
        QCOMPARE(panel.shownCount(), 3);
        QCOMPARE(who->currentIndex(), 2);

        // Search: any case, every word, on top of the person filter.
        search->setText(QStringLiteral("CUE 12"));
        QCOMPARE(shownEdits(panel), (QStringList{QStringLiteral("Renamed cue 12 to Storm")}));
        who->setCurrentIndex(0);
        QCOMPARE(shownEdits(panel), (QStringList{QStringLiteral("Changed gain on cue 12 Thunder"),
                                                 QStringLiteral("Renamed cue 12 to Storm")}));
        // A name finds that person's edits too.
        search->setText(QStringLiteral("heron wind"));
        QCOMPARE(shownEdits(panel), (QStringList{QStringLiteral("Added cue 15 Wind")}));

        // Nothing matches: say so, and how to get back.
        search->setText(QStringLiteral("zebra"));
        QCOMPARE(panel.shownCount(), 0);
        QVERIFY(empty->isVisible());
        QVERIFY(empty->text().startsWith(QStringLiteral("No edits match")));
        search->clear();
        QCOMPARE(panel.shownCount(), 6);
        QVERIFY(!empty->isVisible());

        // The same from code.
        panel.setPersonFilter(id(kHost));
        QCOMPARE(who->currentIndex(), 1);
        QCOMPARE(panel.shownCount(), 3);
        panel.setSearchText(QStringLiteral("gain"));
        QCOMPARE(panel.searchText(), QStringLiteral("gain"));
        QCOMPARE(panel.shownCount(), 1);
        panel.setSearchText(QString());
        panel.setPersonFilter({});
        QCOMPARE(panel.shownCount(), 6);

        // The person filtered on has no edits after a reload: back to everyone.
        panel.setPersonFilter(id(kSam));
        panel.setRows({edit(kHost, QStringLiteral("Brave Otter"), QStringLiteral("Added cue 1"))});
        QCOMPARE(who->currentIndex(), 0);
        QCOMPARE(panel.shownCount(), 1);
    }

    void historyActivatesTheCue()
    {
        ui::HistoryPanel panel;
        auto *view = child<QListView>(panel, "historyView");
        const QUuid storm = QUuid::createUuid(), rain = QUuid::createUuid();
        panel.resize(300, 400);
        panel.setRows({edit(kHost, QStringLiteral("Brave Otter"), QStringLiteral("Added cue 14 Rain"), rain, 3),
                       edit(kSam, QStringLiteral("Velvet Heron"), QStringLiteral("Renamed cue 12 to Storm"), storm, 2),
                       edit(kHost, QStringLiteral("Brave Otter"), QStringLiteral("Changed the mix channels"), {}, 1)});
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QSignalSpy spy(&panel, &ui::HistoryPanel::cueActivated);

        // Double-click.
        const QModelIndex stormRow = view->model()->index(1, 0);
        // One click picks the row and goes nowhere; the double-click goes.
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->visualRect(stormRow).center());
        QCOMPARE(view->currentIndex(), stormRow);
        QCOMPARE(spy.count(), 0);
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, {}, view->visualRect(stormRow).center());
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.last().at(0).toUuid(), storm);

        // Enter on the current row.
        view->setCurrentIndex(view->model()->index(2, 0));
        QTest::keyClick(view, Qt::Key_Return);
        QCOMPARE(spy.count(), 2);
        QCOMPARE(spy.last().at(0).toUuid(), rain);
        QTest::keyClick(view, Qt::Key_Enter);
        QCOMPARE(spy.count(), 3);

        // An edit that isn't about one cue goes nowhere.
        view->setCurrentIndex(view->model()->index(0, 0));
        QTest::keyClick(view, Qt::Key_Return);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {},
                          view->visualRect(view->model()->index(0, 0)).center());
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, {},
                           view->visualRect(view->model()->index(0, 0)).center());
        QCOMPARE(spy.count(), 3);

        // With a filter on, it's the row you see that counts.
        panel.setSearchText(QStringLiteral("rain"));
        view->setCurrentIndex(view->model()->index(0, 0));
        QTest::keyClick(view, Qt::Key_Return);
        QCOMPARE(spy.last().at(0).toUuid(), rain);
    }

    void historyTimes()
    {
        const QDateTime now(QDate(2026, 12, 3), QTime(20, 15));
        QCOMPARE(ui::HistoryPanel::timeText(QDateTime(QDate(2026, 12, 3), QTime(14, 32)), now),
                 QStringLiteral("14:32"));
        QCOMPARE(ui::HistoryPanel::timeText(QDateTime(QDate(2026, 12, 3), QTime(9, 5)), now),
                 QStringLiteral("09:05"));
        const QDate tuesday(2026, 12, 1);
        QCOMPARE(ui::HistoryPanel::timeText(QDateTime(tuesday, QTime(14, 32)), now),
                 QLocale().toString(tuesday, QStringLiteral("ddd")) + QStringLiteral(" 14:32"));
        QCOMPARE(ui::HistoryPanel::timeText({}, now), QString());
    }

    void historyFiveThousandRowsIsQuick()
    {
        QVector<ui::HistoryRow> rows;
        rows.reserve(5000);
        const QUuid cue = QUuid::createUuid();
        for (int i = 0; i < 5000; ++i) {
            const bool sam = i % 3 == 0;
            rows << edit(sam ? kSam : kHost, sam ? QStringLiteral("Velvet Heron") : QStringLiteral("Brave Otter"),
                         QStringLiteral("Changed gain on cue %1 Thunder").arg(i), cue, 5000 - i);
        }

        ui::HistoryPanel panel;
        panel.resize(300, 600);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        QElapsedTimer timer;
        timer.start();
        panel.setRows(rows);
        QCoreApplication::processEvents();
        QCOMPARE(panel.rowCount(), 5000);
        QCOMPARE(shownEdits(panel).first(), QStringLiteral("Changed gain on cue 4999 Thunder"));
        panel.setSearchText(QStringLiteral("cue 49"));
        QCOMPARE(panel.shownCount(), 199);                    // every number with a 49 in it
        panel.setSearchText(QString());
        panel.setPersonFilter(id(kSam));
        QCOMPARE(panel.shownCount(), 1667);
        panel.setPersonFilter({});
        // A busy session on top of a full list: the oldest fall off the end.
        for (int i = 0; i < 500; ++i)
            panel.appendRow(edit(kPriya, QStringLiteral("Quiet Lynx"), QStringLiteral("Moved cue %1").arg(i)));
        QCOMPARE(panel.rowCount(), int(ui::HistoryPanel::kMaxRows));
        QCOMPARE(shownEdits(panel).first(), QStringLiteral("Moved cue 499"));
        QCOMPARE(shownEdits(panel).last(), QStringLiteral("Changed gain on cue 500 Thunder"));
        QVERIFY(!panel.grab().isNull());                      // and paint it
        const qint64 ms = timer.elapsed();
        qInfo("5000 rows: set, search, filter, 500 appends and a paint in %lld ms", ms);
        QVERIFY2(ms < 1000, qPrintable(QStringLiteral("took %1 ms").arg(ms)));
    }

    // ── The name chip ────────────────────────────────────────────────
    void nameChipSaysWhoThisIs()
    {
        ui::NameChip chip;
        QSignalSpy spy(&chip, &ui::NameChip::clicked);
        chip.setName(QStringLiteral("Brave Otter"));
        chip.setColor(ui::CollabPanel::colorFor(id(kHost)));
        QCOMPARE(chip.name(), QStringLiteral("Brave Otter"));
        QCOMPARE(chip.color(), ui::CollabPanel::colorFor(id(kHost)));
        QCOMPARE(chip.text(), QStringLiteral("Brave Otter"));
        QCOMPARE(chip.toolTip(),
                 QStringLiteral("This computer is Brave Otter. Others in a shared show see this name."));
        QVERIFY(chip.sizeHint().height() <= 24);              // sits in a status bar
        const int alone = chip.sizeHint().width();

        chip.setSessionText(QStringLiteral("Hosting"));
        QCOMPARE(chip.sessionText(), QStringLiteral("Hosting"));
        QCOMPARE(chip.text(), QStringLiteral("Brave Otter · Hosting"));
        QVERIFY(chip.sizeHint().width() > alone);
        // "· Joined …" with the dot already on it reads the same.
        chip.setSessionText(QStringLiteral("· Joined Sam's MacBook"));
        QCOMPARE(chip.text(), QStringLiteral("Brave Otter · Joined Sam's MacBook"));
        chip.setSessionText(QString());
        QCOMPARE(chip.text(), QStringLiteral("Brave Otter"));
        QCOMPARE(chip.sizeHint().width(), alone);

        // A very long name can't push the status bar around.
        chip.setName(QString(200, QLatin1Char('W')));
        QVERIFY(chip.sizeHint().width() <= 340);
        chip.setName(QStringLiteral("Brave Otter"));

        chip.show();
        QVERIFY(QTest::qWaitForWindowExposed(&chip));
        QTest::mouseClick(&chip, Qt::LeftButton);
        QCOMPARE(spy.count(), 1);
        QTest::mouseClick(&chip, Qt::RightButton);
        QCOMPARE(spy.count(), 1);
        QTest::keyClick(&chip, Qt::Key_Space);
        QTest::keyClick(&chip, Qt::Key_Return);
        QCOMPARE(spy.count(), 3);
    }

    // ── Who plays what ───────────────────────────────────────────────
    void rolesListMachinesAndGreyTheAbsent()
    {
        ui::RolesEditor ed;
        QCOMPARE(ui::RolesEditor::roles(), (QStringList{QStringLiteral("sound"), QStringLiteral("video"),
                                                        QStringLiteral("control")}));
        QCOMPARE(child<QLabel>(ed, "rolesLabel_sound")->text(), QStringLiteral("Sound"));
        QCOMPARE(child<QLabel>(ed, "rolesLabel_video")->text(), QStringLiteral("Video (picture)"));
        QCOMPARE(child<QLabel>(ed, "rolesLabel_control")->text(), QStringLiteral("Lighting & control"));
        QCOMPARE(child<QLabel>(ed, "rolesExplain")->text(),
                 QStringLiteral("GO stays on this computer; each cue plays on the computer that has its role."));

        // Before anyone is known: just this computer.
        auto *sound = child<QComboBox>(ed, "rolesCombo_sound");
        QCOMPARE(sound->count(), 1);
        QCOMPARE(sound->itemText(0), QStringLiteral("This computer"));

        ed.setMachines(crew());
        for (const char *name : {"rolesCombo_sound", "rolesCombo_video", "rolesCombo_control"}) {
            auto *combo = child<QComboBox>(ed, name);
            QCOMPARE(combo->count(), 3);
            QCOMPARE(combo->itemText(0), QStringLiteral("This computer (Brave Otter)"));
            QVERIFY(combo->itemData(0).toUuid().isNull());
            QCOMPARE(combo->itemText(1), QStringLiteral("Velvet Heron"));
            QCOMPARE(combo->itemData(1).toUuid(), id(kSam));
            QCOMPARE(combo->itemText(2), QStringLiteral("Quiet Lynx — not here"));
            QCOMPARE(combo->itemData(2).toUuid(), id(kPriya));
            // Here: the theme's ink. Not here: greyed.
            const QColor grey = ui::Theme::tokens().ink40;
            QCOMPARE(combo->itemData(2, Qt::ForegroundRole).value<QBrush>().color(), grey);
            QVERIFY(!combo->itemData(1, Qt::ForegroundRole).isValid());
            QCOMPARE(combo->currentIndex(), 0);
        }

        // They arrive: the grey goes.
        ed.setMachines(crew(true, true));
        QCOMPARE(sound->itemText(2), QStringLiteral("Quiet Lynx"));
        QVERIFY(!sound->itemData(2, Qt::ForegroundRole).isValid());
    }

    void rolesReportWhatTheUserPicks()
    {
        ui::RolesEditor ed;
        ed.setMachines(crew());
        auto *sound = child<QComboBox>(ed, "rolesCombo_sound");
        auto *video = child<QComboBox>(ed, "rolesCombo_video");
        auto *control = child<QComboBox>(ed, "rolesCombo_control");
        auto *note = child<QLabel>(ed, "rolesNote");
        QSignalSpy spy(&ed, &ui::RolesEditor::assignmentChanged);

        // From code: shown, not reported back.
        ed.setAssignment(QStringLiteral("sound"), id(kSam));
        QCOMPARE(sound->currentIndex(), 1);
        QCOMPARE(ed.assignment(QStringLiteral("sound")), id(kSam));
        ed.setMachines(crew());                       // people lists refresh all the time
        QCOMPARE(sound->currentIndex(), 1);
        QCOMPARE(spy.count(), 0);
        QVERIFY(note->isHidden());

        // The user picks.
        video->setCurrentIndex(1);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.last().at(0).toString(), QStringLiteral("video"));
        QCOMPARE(spy.last().at(1).toUuid(), id(kSam));
        control->setCurrentIndex(2);
        QCOMPARE(spy.count(), 2);
        QCOMPARE(spy.last().at(0).toString(), QStringLiteral("control"));
        QCOMPARE(spy.last().at(1).toUuid(), id(kPriya));
        // Set to someone who isn't here: allowed, and it says what happens.
        QVERIFY(!note->isHidden());
        QVERIFY(note->text().contains(QStringLiteral("Quiet Lynx")));
        QVERIFY(note->text().contains(QStringLiteral("this computer")));

        // Back to this computer = the null id.
        sound->setCurrentIndex(0);
        QCOMPARE(spy.count(), 3);
        QCOMPARE(spy.last().at(0).toString(), QStringLiteral("sound"));
        QVERIFY(spy.last().at(1).toUuid().isNull());
        QVERIFY(ed.assignment(QStringLiteral("sound")).isNull());

        // A wheel over a closed menu changes nothing.
        QWheelEvent wheel(QPointF(5, 5), video->mapToGlobal(QPointF(5, 5)), {}, QPoint(0, -120),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(video, &wheel);
        QCOMPARE(video->currentIndex(), 1);
        QCOMPARE(spy.count(), 3);

        // They come back: the note goes.
        ed.setMachines(crew(true, true));
        QVERIFY(note->isHidden());
        QCOMPARE(control->currentIndex(), 2);
        QCOMPARE(spy.count(), 3);

        // The host's own id means this computer; an unknown role is ignored.
        ed.setAssignment(QStringLiteral("video"), id(kHost));
        QCOMPARE(video->currentIndex(), 0);
        QVERIFY(ed.assignment(QStringLiteral("video")).isNull());
        ed.setAssignment(QStringLiteral("smoke"), id(kSam));
        QVERIFY(ed.assignment(QStringLiteral("smoke")).isNull());

        // A machine the show names but nobody has seen: the choice is kept.
        const QUuid stranger = QUuid::createUuid();
        ed.setAssignment(QStringLiteral("sound"), stranger);
        QCOMPARE(ed.assignment(QStringLiteral("sound")), stranger);
        QCOMPARE(sound->currentData().toUuid(), stranger);
        QVERIFY(sound->currentText().endsWith(QStringLiteral("— not here")));
        QVERIFY(!note->isHidden());
        QCOMPARE(spy.count(), 3);
    }

    void hostDialogHasTheRolesEditor()
    {
        ui::CollabDialog host(ui::CollabDialog::Mode::Host);
        ui::RolesEditor *ed = host.rolesEditor();
        QVERIFY(ed);
        QVERIFY(host.isAncestorOf(ed));
        QCOMPARE(child<QLabel>(host, "collabRolesCaption")->text(), QStringLiteral("WHO PLAYS WHAT"));
        // There before hosting starts and while it runs.
        QVERIFY(!ed->isHidden());
        host.setRunning(true);
        QVERIFY(!ed->isHidden());

        ed->setMachines(crew());
        QSignalSpy spy(ed, &ui::RolesEditor::assignmentChanged);
        child<QComboBox>(host, "rolesCombo_sound")->setCurrentIndex(1);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.last().at(1).toUuid(), id(kSam));

        ui::CollabDialog join(ui::CollabDialog::Mode::Join);
        QVERIFY(!join.rolesEditor());
    }

    void panelRolesLine()
    {
        ui::CollabPanel panel;
        auto *line = child<QLabel>(panel, "collabRolesLine");
        auto *block = child<QWidget>(panel, "collabRolesBlock");
        QVERIFY(block->isHidden());
        const QString text = QStringLiteral("Sound: Brave Otter · Video: this computer · Control: this computer");
        panel.setRolesLine(text);
        QVERIFY(!block->isHidden());
        QCOMPARE(panel.rolesLine(), text);
        // Same words on screen (spaces inside a part don't break).
        QCOMPARE(line->text().replace(QChar(0x00A0), QLatin1Char(' ')), text);
        panel.setRolesLine(QString());
        QVERIFY(block->isHidden());
    }

    // ── Part 3 ──────────────────────────────────────────────────────────

    void shareListsTicksEmitOnlyForTheUser()
    {
        ui::ShareListsEditor ed;
        const QUuid main = QUuid::createUuid(), board = QUuid::createUuid(), mix = QUuid::createUuid();
        QSignalSpy spy(&ed, &ui::ShareListsEditor::sharedChanged);
        ed.setLists({ { main, QStringLiteral("Main"), QStringLiteral("normal"), true },
                      { board, QStringLiteral("SFX"), QStringLiteral("soundboard"), true },
                      { mix, QStringLiteral("DCAs"), QStringLiteral("mix"), false } });
        QCOMPARE(spy.count(), 0);
        auto *list = child<QListWidget>(ed, "collabShareList");
        QCOMPARE(list->count(), 3);
        QVERIFY(list->item(1)->text().contains(QStringLiteral("Soundboard")));
        QVERIFY(list->item(2)->text().contains(QStringLiteral("Mix (DCA)")));
        QCOMPARE(list->item(2)->checkState(), Qt::Unchecked);
        QCOMPARE(ed.sharedCount(), 2);
        QVERIFY(child<QLabel>(ed, "collabShareNote")->text().contains(QStringLiteral("2 of 3")));
        list->item(0)->setCheckState(Qt::Unchecked);            // the user unticks Main
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy[0].at(0).toUuid(), main);
        QCOMPARE(spy[0].at(1).toBool(), false);
        QCOMPARE(ed.lists().at(0).shared, false);
    }

    void playsOnPickerChoices()
    {
        ui::PlaysOnPicker pick;
        const QString sam = QUuid::createUuid().toString(), gone = QUuid::createUuid().toString();
        pick.setMachines({ { sam, QStringLiteral("Sam"), true } });
        QSignalSpy spy(&pick, &ui::PlaysOnPicker::valueChosen);
        QCOMPARE(pick.currentText(), QStringLiteral("Default (by role)"));
        pick.setValue(QStringLiteral("host"), {});
        QCOMPARE(pick.currentText(), QStringLiteral("This computer (the host)"));
        pick.setValue(sam, QStringLiteral("Sam"));
        QCOMPARE(pick.currentText(), QStringLiteral("Sam"));
        // A machine the show remembers but that isn't here stays, marked.
        pick.setValue(gone, QStringLiteral("Velvet Heron"));
        QCOMPARE(pick.currentText(), QStringLiteral("Velvet Heron (not here)"));
        QCOMPARE(spy.count(), 0);                                // only the user's picks emit
        // The user picks Sam.
        int samRow = -1;
        for (int i = 0; i < pick.count(); ++i) if (pick.itemText(i) == QStringLiteral("Sam")) samRow = i;
        QVERIFY(samRow > 0);
        emit pick.activated(samRow);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy[0].at(0).toString(), sam);
        QCOMPARE(spy[0].at(1).toString(), QStringLiteral("Sam"));
        QCOMPARE(ui::PlaysOnPicker::label({}, {}), QStringLiteral("Default (by role)"));
    }

    void hostDialogGuestGoAndShareSection()
    {
        ui::CollabDialog host(ui::CollabDialog::Mode::Host);
        QVERIFY(host.shareEditor());
        QVERIFY(host.isAncestorOf(host.shareEditor()));
        QCOMPARE(child<QLabel>(host, "collabShareCaption")->text(), QStringLiteral("SHARED WITH GUESTS"));
        auto *mode = child<QComboBox>(host, "collabGuestGo");
        QVERIFY(!mode->isEnabled());                             // only with "Guests can GO"
        host.setAllowGo(true);
        QVERIFY(mode->isEnabled());
        QVERIFY(host.guestGoOwn());
        QSignalSpy spy(&host, &ui::CollabDialog::guestGoOwnChanged);
        host.setGuestGoOwn(false);
        QCOMPARE(spy.count(), 0);
        QVERIFY(!host.guestGoOwn());
        emit mode->activated(0);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy[0].at(0).toBool(), true);

        ui::CollabDialog join(ui::CollabDialog::Mode::Join);
        QVERIFY(!join.shareEditor());

        ui::CollabPanel panel;
        QVERIFY(panel.shareEditor());
        auto *block = child<QWidget>(panel, "collabShareBlock");
        QVERIFY(block->isHidden());
        panel.setShareVisible(true);
        QVERIFY(!block->isHidden());
    }

    // QUEWI_RENDER_DIR=<folder>: write PNGs of the widgets with the app's
    // theme, to check the look.
    void renderForLooking()
    {
        const QString dir = qEnvironmentVariable("QUEWI_RENDER_DIR");
        if (dir.isEmpty()) QSKIP("QUEWI_RENDER_DIR not set");
        QDir().mkpath(dir);
        Q_INIT_RESOURCE(resources);
        qApp->setStyleSheet(ui::Theme::load(QStringLiteral("quewi-dark")));
        const auto save = [&](QWidget &w, const char *name) {
            w.show();                    // offscreen: nothing appears on the desktop
            QVERIFY(QTest::qWaitForWindowExposed(&w));
            QCoreApplication::processEvents();
            QVERIFY(w.grab().save(QDir(dir).filePath(QLatin1String(name))));
        };

        const QVector<collab::Person> people{
            person(kHost, QStringLiteral("Booth-PC"), true),
            person(kSam, QStringLiteral("Sam (lighting)")),
            person(kPriya, QStringLiteral("Priya"))};

        {
            ui::CollabDialog dlg(ui::CollabDialog::Mode::Host);
            save(dlg, "host-idle.png");
            dlg.setCode(QStringLiteral("482913"));
            dlg.setAddressLine(QStringLiteral("Booth-PC · 192.168.1.20 · port 53560"));
            dlg.setRunning(true);
            save(dlg, "host-running-empty.png");
            dlg.setPeople(people);
            save(dlg, "host-running.png");
        }
        {
            ui::CollabDialog dlg(ui::CollabDialog::Mode::Join);
            save(dlg, "join-empty.png");
            dlg.setMyName(QStringLiteral("Sam (lighting)"));
            dlg.setHosts({found(QStringLiteral("Booth-PC"), QStringLiteral("Into the Woods"),
                                QStringLiteral("192.168.1.20"), 53560),
                          found(QStringLiteral("Matthew's MacBook Pro"), QStringLiteral("Into the Woods — rehearsal copy"),
                                QStringLiteral("192.168.1.31"), 53560)});
            child<QListWidget>(dlg, "collabHosts")->setCurrentRow(0);
            child<QLineEdit>(dlg, "collabCodeEdit")->setText(QStringLiteral("48291"));
            child<QPushButton>(dlg, "collabJoin")->click();
            save(dlg, "join-error.png");
            child<QLineEdit>(dlg, "collabCodeEdit")->setText(QStringLiteral("482913"));
            dlg.setStatus(QStringLiteral("Connecting to Booth-PC…"), false);
            dlg.setBusy(true);
            save(dlg, "join-busy.png");
        }
        {
            const QUuid thunder = QUuid::createUuid(), rain = QUuid::createUuid(), band = QUuid::createUuid();
            const auto cueLabel = [&](const QUuid &id) {
                return id == thunder ? QStringLiteral("12 · Thunder")
                     : id == rain    ? QStringLiteral("11 · Rain bed, long fade under the scene change")
                     : id == band    ? QStringLiteral("9 · Band — Act 1 finale")
                                     : QString();
            };
            QVector<collab::Person> here = people;
            here[1].cue = thunder;
            here[2].cue = rain;

            ui::CollabPanel hosting;
            hosting.setSessionLine(QStringLiteral("Hosting · code 482913"));
            hosting.setLeaveText(QStringLiteral("Stop hosting"));
            hosting.setPeople(here, cueLabel);
            hosting.resize(280, 420);
            save(hosting, "panel-hosting.png");

            ui::CollabPanel joined;
            joined.setSessionLine(QStringLiteral("Joined Booth-PC · Into the Woods"));
            joined.setPeople(here, cueLabel);
            joined.resize(280, 560);
            collab::HostState s;
            s.standby = thunder;
            s.playing = {rain, band};
            s.allowGo = true;
            joined.setHostState(s, cueLabel);
            save(joined, "panel-joined.png");
            s.locked = true;
            s.allowGo = false;
            s.playing.clear();
            joined.setHostState(s, cueLabel);
            save(joined, "panel-joined-locked.png");
        }

        // ── Part 2: who plays what, the name chip, the edit history ──
        {
            ui::CollabDialog dlg(ui::CollabDialog::Mode::Host);
            dlg.rolesEditor()->setMachines(crew());
            save(dlg, "host-roles-idle.png");
            dlg.setCode(QStringLiteral("482913"));
            dlg.setAddressLine(QStringLiteral("Brave Otter · 192.168.1.20 · port 53560"));
            dlg.setRunning(true);
            dlg.setPeople({person(kHost, QStringLiteral("Brave Otter"), true),
                           person(kSam, QStringLiteral("Velvet Heron"))});
            dlg.rolesEditor()->setAssignment(QStringLiteral("video"), id(kSam));
            save(dlg, "host-roles-running.png");
            dlg.rolesEditor()->setAssignment(QStringLiteral("sound"), id(kPriya));
            QCoreApplication::processEvents();
            save(dlg, "host-roles-absent.png");
            qInfo("host dialog with roles: %d x %d", dlg.width(), dlg.height());

            auto *combo = child<QComboBox>(dlg, "rolesCombo_video");
            combo->showPopup();
            QCoreApplication::processEvents();
            QVERIFY(combo->view()->window()->grab().save(QDir(dir).filePath(QStringLiteral("roles-menu.png"))));
            combo->hidePopup();
        }
        {
            // Part 3: the guest GO choice and the "Shared with guests" ticks.
            ui::CollabDialog dlg(ui::CollabDialog::Mode::Host);
            dlg.rolesEditor()->setMachines(crew());
            dlg.setAllowGo(true);
            dlg.shareEditor()->setLists({
                { QUuid::createUuid(), QStringLiteral("Act 1"), QStringLiteral("normal"), true },
                { QUuid::createUuid(), QStringLiteral("Act 2 — the long name for the second act"), QStringLiteral("normal"), true },
                { QUuid::createUuid(), QStringLiteral("SFX board"), QStringLiteral("soundboard"), true },
                { QUuid::createUuid(), QStringLiteral("DCAs"), QStringLiteral("mix"), false },
                { QUuid::createUuid(), QStringLiteral("Band"), QStringLiteral("normal"), false } });
            dlg.setCode(QStringLiteral("482913"));
            dlg.setAddressLine(QStringLiteral("Brave Otter · 192.168.1.20 · port 53560"));
            dlg.setRunning(true);
            save(dlg, "host-share.png");
            qInfo("host dialog with sharing: %d x %d", dlg.width(), dlg.height());
            ui::PlaysOnPicker pick;
            pick.setMachines({ { QUuid::createUuid().toString(), QStringLiteral("Velvet Heron"), true },
                               { QUuid::createUuid().toString(), QStringLiteral("Jolly Newt"), false } });
            pick.resize(220, pick.sizeHint().height());
            save(pick, "plays-on-picker.png");
        }
        {
            QWidget card;
            card.setStyleSheet(QStringLiteral("background:%1;").arg(ui::Theme::tokens().bgDeep.name()));
            auto *lay = new QVBoxLayout(&card);
            lay->setContentsMargins(20, 16, 20, 16);
            auto *ed = new ui::RolesEditor(&card);
            ed->setMachines(crew());
            ed->setAssignment(QStringLiteral("sound"), id(kSam));
            ed->setAssignment(QStringLiteral("video"), id(kPriya));
            ed->setAssignment(QStringLiteral("control"), id(kPriya));
            lay->addWidget(ed);
            card.resize(440, card.sizeHint().height());
            save(card, "roles-editor.png");
        }
        {
            // The chip where it lives: the right corner of a status bar.
            const auto bar = [&](const QString &session, const char *file) {
                QStatusBar status;
                status.setSizeGripEnabled(false);
                status.showMessage(QStringLiteral("Saved Into the Woods"));
                auto *chip = new ui::NameChip(&status);
                chip->setName(QStringLiteral("Brave Otter"));
                chip->setColor(ui::CollabPanel::colorFor(id(kHost)));
                chip->setSessionText(session);
                status.addPermanentWidget(chip);
                status.setFocusPolicy(Qt::StrongFocus);
                status.setFocus();                 // the chip isn't where the keyboard is
                status.resize(520, status.sizeHint().height());
                save(status, file);
                qInfo("chip: %d x %d", chip->width(), chip->height());
            };
            bar(QString(), "chip-alone.png");
            bar(QStringLiteral("Hosting"), "chip-hosting.png");
            bar(QStringLiteral("Joined Sam's MacBook"), "chip-joined.png");
        }
        {
            ui::HistoryPanel empty;
            empty.resize(300, 360);
            save(empty, "history-empty.png");

            const QUuid c = QUuid::createUuid();
            const QDateTime now = QDateTime::currentDateTime();
            const auto at = [&](const char *who, const QString &name, const QString &text, int minutesAgo,
                                bool aboutCue = true) {
                ui::HistoryRow r = edit(who, name, text, aboutCue ? c : QUuid());
                r.when = now.addSecs(-60 * minutesAgo);
                return r;
            };
            const QString otter = QStringLiteral("Brave Otter"), heron = QStringLiteral("Velvet Heron"),
                          lynx = QStringLiteral("Quiet Lynx");
            QVector<ui::HistoryRow> rows{
                at(kHost, otter, QStringLiteral("Added cue 1 House music"), 60 * 26),
                at(kHost, otter, QStringLiteral("Renamed list Main to Act 1"), 60 * 25, false),
                at(kSam, heron, QStringLiteral("Added cue 14 Rain"), 95),
                at(kSam, heron, QStringLiteral("Changed the fade on cue 14 Rain"), 94),
                at(kPriya, lynx, QStringLiteral("Changed the picture on cue 20 Forest projection, wide"), 61),
                at(kHost, otter, QStringLiteral("Moved cue 3"), 40),
                at(kHost, otter, QStringLiteral("Changed the mix channels"), 33, false),
                at(kSam, heron, QStringLiteral("Removed cue 9"), 21),
                at(kPriya, lynx, QStringLiteral("Changed the target of cue 22"), 12),
                at(kHost, otter, QStringLiteral("Changed gain on cue 12 Thunder"), 6),
                at(kSam, heron, QStringLiteral("Renamed cue 12 to Storm"), 2),
                at(kHost, otter, QStringLiteral("Changed gain on cue 12 Storm"), 0)};

            ui::HistoryPanel panel;
            panel.resize(300, 520);
            panel.setRows(rows);
            child<QListView>(panel, "historyView")->setCurrentIndex(
                child<QListView>(panel, "historyView")->model()->index(1, 0));
            save(panel, "history.png");
            panel.resize(520, 520);
            save(panel, "history-wide.png");
            panel.resize(300, 520);
            panel.setPersonFilter(id(kSam));
            panel.setSearchText(QStringLiteral("cue 14"));
            save(panel, "history-filtered.png");
            panel.setSearchText(QStringLiteral("smoke machine"));
            save(panel, "history-no-match.png");

            auto *who = child<QComboBox>(panel, "historyPerson");
            who->showPopup();
            QCoreApplication::processEvents();
            QVERIFY(who->view()->window()->grab().save(QDir(dir).filePath(QStringLiteral("history-menu.png"))));
            who->hidePopup();
        }
        {
            ui::CollabPanel hosting;
            hosting.setSessionLine(QStringLiteral("Hosting · code 482913"));
            hosting.setLeaveText(QStringLiteral("Stop hosting"));
            hosting.setPeople({person(kHost, QStringLiteral("Brave Otter"), true),
                               person(kSam, QStringLiteral("Velvet Heron")),
                               person(kPriya, QStringLiteral("Quiet Lynx"))}, {});
            hosting.setRolesLine(QStringLiteral("Sound: Velvet Heron · Video: Quiet Lynx · Control: this computer"));
            hosting.resize(280, 420);
            save(hosting, "panel-roles.png");
        }
    }
};

QTEST_MAIN(CollabUiTests)
#include "test_collab_ui.moc"
