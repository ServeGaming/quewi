#include <QTest>
#include <QElapsedTimer>
#include <QApplication>
#include <QPushButton>
#include <QCheckBox>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>

#include "ui/PreferencesDialog.h"
#include "ui/TransportBar.h"

using namespace quewi;

// The bottom bar's GO Both: hidden until a Matrix List is up, then sits
// beside GO and fires sound + lights in one press.
class TransportBarTests : public QObject {
    Q_OBJECT

private slots:
    void goBothShowsOnlyWhenAsked()
    {
        ui::TransportBar bar;
        bar.resize(1100, 120);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));

        auto *both = bar.findChild<QPushButton *>(QStringLiteral("goBothButton"));
        auto *go   = bar.findChild<QPushButton *>(QStringLiteral("goButton"));
        QVERIFY(both && go);
        QVERIFY(!both->isVisible());                  // not a Matrix List: no GO Both

        QSignalSpy pressed(&bar, &ui::TransportBar::goBothPressed);
        QSignalSpy goPressed(&bar, &ui::TransportBar::goPressed);

        // Matrix List up, but nothing to fire: shown, greyed out.
        bar.setGoBothState(true, false, QStringLiteral("No desk"));
        QVERIFY(both->isVisible());
        QVERIFY(!both->isEnabled());
        QCOMPARE(both->toolTip(), QStringLiteral("No desk"));
        QTest::mouseClick(both, Qt::LeftButton);
        QCOMPARE(pressed.count(), 0);

        bar.setGoBothState(true, true, QStringLiteral("Fire sound 1.00 and LX 5 together"));
        QVERIFY(both->isEnabled());
        QCOMPARE(both->property("state").toString(), QStringLiteral("ready"));
        // Right beside GO, on its left.
        QVERIFY(both->geometry().right() < go->geometry().left());
        QVERIFY(go->geometry().left() - both->geometry().right() < 40);
        QTest::mouseClick(both, Qt::LeftButton);
        QCOMPARE(pressed.count(), 1);
        QCOMPARE(goPressed.count(), 0);              // GO Both is its own signal
        QCOMPARE(both->focusPolicy(), Qt::NoFocus);  // Space stays the plain GO

        // Leaving the Matrix List hides it again.
        bar.setGoBothState(false, false, QString());
        QVERIFY(!both->isVisible());
        QVERIFY(!both->isEnabled());
    }

    // Per-list GO buttons: only with 2+ lists AND the preference on; one per
    // list in order; they fire their own signal; and never widen the bar.
    void perListButtons()
    {
        ui::TransportBar bar;
        bar.resize(1100, 120);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        auto *strip = bar.findChild<QWidget *>(QStringLiteral("listGoStrip"));
        QVERIFY(strip);
        auto row = [](const char *id, const char *name, bool ready = true) {
            ui::TransportBar::ListGo g;
            g.id = QString::fromLatin1(id); g.name = QString::fromLatin1(name);
            g.ready = ready; g.tooltip = QStringLiteral("next: ") + g.name;
            return g;
        };
        // One list: the plain GO is its GO, no extra buttons.
        bar.setListGoButtons({ row("a", "Act 1") });
        QVERIFY(!strip->isVisible());
        // Two lists: one button each, in order.
        bar.setListGoButtons({ row("a", "Act 1"), row("b", "Act 2", false) });
        QVERIFY(strip->isVisible());
        auto *a = bar.listGoButton(QStringLiteral("a"));
        auto *b = bar.listGoButton(QStringLiteral("b"));
        QVERIFY(a && b);
        QCOMPARE(a->text(), QStringLiteral("GO · Act 1"));
        QVERIFY(a->geometry().left() < b->geometry().left());
        QCOMPARE(a->property("state").toString(), QStringLiteral("ready"));
        QCOMPARE(b->property("state").toString(), QStringLiteral("standby"));   // nothing left: dim, still clickable
        QVERIFY(a->isEnabled() && b->isEnabled());
        QCOMPARE(a->toolTip(), QStringLiteral("next: Act 1"));
        QCOMPARE(a->focusPolicy(), Qt::NoFocus);        // Space stays the plain GO

        QSignalSpy lp(&bar, &ui::TransportBar::listGoPressed);
        QSignalSpy goSpy(&bar, &ui::TransportBar::goPressed);
        QTest::mouseClick(a, Qt::LeftButton);
        QCOMPARE(lp.count(), 1);
        QCOMPARE(lp.first().first().toString(), QStringLiteral("a"));
        QCOMPARE(goSpy.count(), 0);

        bar.setListGoState(QStringLiteral("b"), true, QStringLiteral("now b"));
        QCOMPARE(b->property("state").toString(), QStringLiteral("ready"));
        QCOMPARE(b->toolTip(), QStringLiteral("now b"));

        // The preference turns them all off, and back on.
        bar.setListGoEnabled(false);
        QVERIFY(!strip->isVisible());
        bar.setListGoEnabled(true);
        QVERIFY(strip->isVisible());

        // Back to one list (a list removed): they go away.
        bar.setListGoButtons({ row("a", "Act 1") });
        QVERIFY(!strip->isVisible());
    }

    // The bar's minimum width must not follow the number or names of lists:
    // that once squeezed the Inspector.
    void minimumWidthIndependentOfLists()
    {
        ui::TransportBar bar;
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        const int base = bar.minimumSizeHint().width();
        const int baseHint = bar.sizeHint().width();
        QList<ui::TransportBar::ListGo> many;
        for (int i = 0; i < 30; ++i) {
            ui::TransportBar::ListGo g;
            g.id = QString::number(i);
            g.name = QStringLiteral("Act %1 with a very long name that keeps going and going").arg(i);
            g.ready = true;
            many.append(g);
        }
        bar.setListGoButtons(many);
        QCOMPARE(bar.minimumSizeHint().width(), base);
        QVERIFY(bar.sizeHint().width() <= baseHint + 1);
        // The buttons themselves elide rather than grow without bound.
        auto *b = bar.listGoButton(QStringLiteral("0"));
        QVERIFY(b);
        QVERIFY(b->width() <= 200);
        // (Qt's ellipsis is U+2026 or "..." depending on the font.)
        QVERIFY(b->text().endsWith(QChar(0x2026)) || b->text().endsWith(QStringLiteral("...")));
        QVERIFY(b->text().size() < 40);
        bar.setListGoEnabled(false);
        QCOMPARE(bar.minimumSizeHint().width(), base);
    }

    // The GO buttons page: defaults ON, a change is saved under transport/…
    // and announced so the window applies it live.
    void preferencesPage()
    {
        QStandardPaths::setTestModeEnabled(true);
        QSettings s(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        s.remove(QStringLiteral("transport"));
        ui::PreferencesDialog dlg(nullptr, nullptr);
        dlg.showPage(QStringLiteral("GO buttons"));
        dlg.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dlg));
        auto cb = [&](const char *n) { return dlg.findChild<QCheckBox *>(QString::fromLatin1(n)); };
        for (const char *n : { "prefListGo", "prefShowGo", "prefShowDcaGo", "prefShowGoBoth",
                               "prefShowAdvance", "prefShowPause", "prefShowFadeAll", "prefShowPanic" }) {
            QVERIFY2(cb(n), n);
            QVERIFY2(cb(n)->isChecked(), n);                 // everything on by default
        }
        QVERIFY(cb("prefListGo")->isVisible());
        const QString dir = qEnvironmentVariable("QUEWI_GRAB_DIR");
        if (!dir.isEmpty()) dlg.grab().save(dir + QStringLiteral("/prefs_go_buttons.png"));

        QSignalSpy changed(&dlg, &ui::PreferencesDialog::transportButtonsChanged);
        cb("prefListGo")->setChecked(false);
        cb("prefShowPanic")->setChecked(false);
        QCOMPARE(changed.count(), 2);
        QSettings after(QStringLiteral("ServeGaming"), QStringLiteral("quewi"));
        QCOMPARE(after.value(ui::TransportBar::listGoSettingsKey(), true).toBool(), false);
        QCOMPARE(after.value(QStringLiteral("transport/showPanic"), true).toBool(), false);
        QCOMPARE(after.value(QStringLiteral("transport/showGo"), true).toBool(), true);
        after.remove(QStringLiteral("transport"));
    }

    // Each button can be hidden for good; GO Both / ADVANCE need both their own
    // state and the choice; hiding one never disables anything else.
    void hideButtons()
    {
        ui::TransportBar bar;
        bar.resize(1100, 120);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        auto btn = [&](const char *n) { return bar.findChild<QPushButton *>(QString::fromLatin1(n)); };
        const struct { ui::TransportBar::Button b; const char *obj; } plain[] = {
            { ui::TransportBar::Button::Go, "goButton" },
            { ui::TransportBar::Button::DcaGo, "dcaGoButton" },
        };
        for (const auto &p : plain) {
            QVERIFY(btn(p.obj)->isVisible());
            bar.setButtonShown(p.b, false);
            QVERIFY(!btn(p.obj)->isVisible());
            QVERIFY(!bar.buttonShown(p.b));
            bar.setButtonShown(p.b, true);
            QVERIFY(btn(p.obj)->isVisible());
        }
        const auto buttons = bar.findChildren<QPushButton *>();
        auto byText = [&](const QString &t) -> QPushButton * {
            for (auto *b : buttons) if (b->text() == t) return b;
            return nullptr;
        };
        const struct { ui::TransportBar::Button b; QString text; } named[] = {
            { ui::TransportBar::Button::Pause, QStringLiteral("Pause") },
            { ui::TransportBar::Button::FadeAll, QStringLiteral("Fade All") },
            { ui::TransportBar::Button::Panic, QStringLiteral("Panic") },
        };
        for (const auto &n : named) {
            auto *w = byText(n.text);
            QVERIFY2(w, qPrintable(n.text));
            QVERIFY(w->isVisible());
            bar.setButtonShown(n.b, false);
            QVERIFY(!w->isVisible());
            bar.setButtonShown(n.b, true);
            QVERIFY(w->isVisible());
        }
        // GO Both: hidden by choice even when a Matrix List wants it.
        bar.setButtonShown(ui::TransportBar::Button::GoBoth, false);
        bar.setGoBothState(true, true, QStringLiteral("x"));
        QVERIFY(!btn("goBothButton")->isVisible());
        bar.setButtonShown(ui::TransportBar::Button::GoBoth, true);
        QVERIFY(btn("goBothButton")->isVisible());
        bar.setGoBothState(false, false, QString());
        QVERIFY(!btn("goBothButton")->isVisible());
        // ADVANCE likewise.
        bar.setButtonShown(ui::TransportBar::Button::Advance, false);
        bar.setAdvanceState(true, true, QStringLiteral("Vamp"), QStringLiteral("t"));
        QVERIFY(!btn("advanceButton")->isVisible());
        bar.setButtonShown(ui::TransportBar::Button::Advance, true);
        QVERIFY(btn("advanceButton")->isVisible());
        // Settings keys are the documented ones.
        QCOMPARE(ui::TransportBar::settingsKey(ui::TransportBar::Button::Go), QStringLiteral("transport/showGo"));
        QCOMPARE(ui::TransportBar::listGoSettingsKey(), QStringLiteral("transport/listGoButtons"));
    }

    // Hold Fade All: a short click is the plain Fade All; held ~0.5 s it asks
    // for fade-and-pause instead and the release is not also a Fade All.
    void holdingFadeAllFadesAndPauses()
    {
        ui::TransportBar bar;
        bar.resize(1100, 120);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        auto *fade = bar.findChildren<QPushButton *>().value(0);
        for (auto *b : bar.findChildren<QPushButton *>())
            if (b->text() == QStringLiteral("Fade All")) fade = b;
        QVERIFY(fade && fade->text() == QStringLiteral("Fade All"));
        QSignalSpy plain(&bar, &ui::TransportBar::fadeAllPressed);
        QSignalSpy held(&bar, &ui::TransportBar::fadeAllHeld);
        QSignalSpy in(&bar, &ui::TransportBar::fadeInPressed);

        // Off (the bar's own default): a long press is still a plain Fade All.
        QVERIFY(!bar.holdFadeEnabled());
        QTest::mousePress(fade, Qt::LeftButton);
        QTest::qWait(700);
        QTest::mouseRelease(fade, Qt::LeftButton);
        QCOMPARE(held.count(), 0);
        QCOMPARE(plain.count(), 1);

        bar.setHoldFadeEnabled(true);
        QTest::mouseClick(fade, Qt::LeftButton);            // quick click
        QCOMPARE(plain.count(), 2);
        QCOMPARE(held.count(), 0);

        QTest::mousePress(fade, Qt::LeftButton);
        QTest::qWait(250);
        QCOMPARE(held.count(), 0);                          // not yet
        QTest::qWait(450);                                  // past 500 ms, still down
        QCOMPARE(held.count(), 1);
        QTest::mouseRelease(fade, Qt::LeftButton);
        QCOMPARE(plain.count(), 2);                         // the release is not a Fade All
        QCOMPARE(held.count(), 1);

        // …and the next ordinary click is a normal one again.
        QTest::mouseClick(fade, Qt::LeftButton);
        QCOMPARE(plain.count(), 3);
        QCOMPARE(in.count(), 0);
    }

    void fadePausedTurnsIntoFadeInAndBlinks()
    {
        ui::TransportBar bar;
        bar.resize(1100, 120);
        bar.show();
        QVERIFY(QTest::qWaitForWindowExposed(&bar));
        QPushButton *fade = nullptr, *pause = nullptr;
        for (auto *b : bar.findChildren<QPushButton *>()) {
            if (b->text() == QStringLiteral("Fade All")) fade = b;
            if (b->text() == QStringLiteral("Pause")) pause = b;
        }
        QVERIFY(fade && pause);
        QVERIFY(!bar.blinking());
        QSignalSpy plain(&bar, &ui::TransportBar::fadeAllPressed);
        QSignalSpy in(&bar, &ui::TransportBar::fadeInPressed);

        bar.setFadePaused(true);
        QCOMPARE(fade->text(), QStringLiteral("Fade In"));
        QCOMPARE(pause->text(), QStringLiteral("Resume"));
        QVERIFY(bar.blinking());
        // The pulse: it must change phase, and slowly (about once a second).
        // Waits for the flips rather than a fixed time (slow CI runners).
        const bool a = bar.blinkLit();
        QTRY_VERIFY_WITH_TIMEOUT(bar.blinkLit() != a, 3000);
        QElapsedTimer phase;
        phase.start();
        QTRY_VERIFY_WITH_TIMEOUT(bar.blinkLit() == a, 3000);
        QVERIFY2(phase.elapsed() >= 350, "blinks too fast");

        QTest::mouseClick(fade, Qt::LeftButton);            // Fade In is its own request
        QCOMPARE(in.count(), 1);
        QCOMPARE(plain.count(), 0);

        bar.setFadePaused(false);
        QCOMPARE(fade->text(), QStringLiteral("Fade All"));
        QCOMPARE(pause->text(), QStringLiteral("Pause"));
        QVERIFY(!bar.blinking());
        QVERIFY(!bar.blinkLit());

        // A plain Pause still labels itself, and fade-paused wins over it.
        bar.setPaused(true);
        QCOMPARE(pause->text(), QStringLiteral("Resume"));
        bar.setPaused(false);
        QCOMPARE(pause->text(), QStringLiteral("Pause"));
    }
};

QTEST_MAIN(TransportBarTests)
#include "test_transport_bar.moc"
