#include <QTest>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QHash>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>

#include "collab/CollabTypes.h"
#include "ui/CollabDialog.h"
#include "ui/CollabPanel.h"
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

    // QUEWI_RENDER_DIR=<folder>: write PNGs of both widgets with the app's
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
    }
};

QTEST_MAIN(CollabUiTests)
#include "test_collab_ui.moc"
