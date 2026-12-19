// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include "PushPause.h"

// The push pause's switch (Settings > App > Notifications): off, an account
// with push registered never pauses; on, it does again.
class TestPushPause : public QObject
{
    Q_OBJECT
private slots:
    // Planted-bug: the switch not read (wanted() without switchOn)
    void theSwitchDecides()
    {
        QVERIFY(PushPause::wanted(true, true, false, false, true));
        QVERIFY(!PushPause::wanted(false, true, false, false, true));
        QVERIFY(PushPause::wanted(true, true, false, false, true));
    }
    // the rest still holds with the switch on
    void onlyWithPushAndAWindow()
    {
        QVERIFY(!PushPause::wanted(true, false, false, false, true));  // logged out
        QVERIFY(!PushPause::wanted(true, true, true, false, true));    // classic sync
        QVERIFY(!PushPause::wanted(true, true, false, true, true));    // stand-in, push-woken
        QVERIFY(!PushPause::wanted(true, true, false, false, false));  // no push registered
    }
};

QTEST_GUILESS_MAIN(TestPushPause)
#include "tst_pushpause.moc"
