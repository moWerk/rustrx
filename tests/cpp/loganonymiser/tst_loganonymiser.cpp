// SPDX-License-Identifier: GPL-3.0-or-later
// The debug log as it is shared (LogAnonymiser.h): every ID becomes a
// number that stays the same within one log, addresses, paths and names
// go, and the rest of a line stays as it was. sample.log is made up,
// shaped like the lines of a real app.log (the C2's, 0.8.9), with the
// kinds of IDs the code and the SDK log.
#include "LogAnonymiser.h"

#include <QElapsedTimer>
#include <QFile>
#include <QtTest>

static const QStringList kOwn = { QStringLiteral("@me-fixture:home-example.net"),
                                  QStringLiteral("@second-own:other-example.org") };

class TestLogAnonymiser : public QObject
{
    Q_OBJECT
    QString m_sample;
    QString m_out;
    QStringList m_lines;

    QString line(const QString &containing) const
    {
        for (const QString &l : m_lines)
            if (l.contains(containing))
                return l;
        return QString();
    }

private slots:
    void initTestCase()
    {
        QFile f(QStringLiteral(RUSTRX_ROOT "/tests/cpp/loganonymiser/sample.log"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        m_sample = QString::fromUtf8(f.readAll());
        m_out = LogAnonymiser::anonymise(m_sample, kOwn);
        m_lines = m_out.split(QLatin1Char('\n'));
        QCOMPARE(m_lines.size(), m_sample.split(QLatin1Char('\n')).size());
    }

    // Planted-bug: number() counting per call instead of looking the key up
    void sameIdSameNumber()
    {
        // the room in the command and percent-encoded in the URL
        QVERIFY(line("cmd=open_room").endsWith(QLatin1String("room=room1")));
        QVERIFY(line("error sending request").contains(QLatin1String("/rooms/room1/send/")));
        // the legacy room three times, the user twice, the event twice
        QVERIFY(line("cmd=room_settings").endsWith(QLatin1String("room=room2")));
        QVERIFY(line("voip: invite from").contains(QLatin1String("in room2.")));
        QVERIFY(line("voip: answer to").contains(QLatin1String("room=room2")));
        QVERIFY(line("notification: message from").contains(QLatin1String("from user1 (this user)")));
        QVERIFY(line("voip: invite from").contains(QLatin1String("from user1,")));
        QVERIFY(line("voip: answer to").contains(QLatin1String("to event1 in")));
        QVERIFY(line("call: member event").contains(QLatin1String("event=event1 sender=user4")));
        // the media as mxc and in a thumbnail URL
        QVERIFY(line("get_media").contains(QLatin1String("mxc=media1 thumb")));
        QVERIFY(line("media/thumbnail").contains(QLatin1String("/_matrix/client/v1/media/thumbnail/media1?[cut]")));
        // a device named twice
        QVERIFY(line("new device").contains(QLatin1String("DeviceId(\"device2\")")));
        QVERIFY(line("claiming keys").contains(QLatin1String("device_ids=[\"device2\", \"device3\"]")));
        QVERIFY(line("keys for device_id").contains(QLatin1String("device_id=device1")));
        // the alias as itself and percent-encoded in a matrix.to link
        QVERIFY(line("via https://matrix.to").contains(QLatin1String("join: alias1 via https://matrix.to/#/alias1?[cut]")));
        QVERIFY(line("join by alias").contains(QLatin1String("(alias1)")));
        // one server, wherever it stands
        const QString preview = line("preview host=");
        QVERIFY(preview.contains(QLatin1String("host=server")));
        const QString host = preview.mid(preview.indexOf(QLatin1String("host=")) + 5).section(QLatin1Char(' '), 0, 0);
        QVERIFY(line("cannot reach").endsWith(QLatin1String("cannot reach ") + host));
    }

    // other people's local parts are not looked for as words: "info" and
    // "core" are words of the log itself
    // Planted-bug: every user's local part replaced alone, without case
    void othersLocalpartsStayWords()
    {
        const QString l = line("invite from");
        QVERIFY(l.contains(QLatin1String("I core:  INFO rustrx::core::sync: invite from user")));
        QVERIFY(l.endsWith(QLatin1String(", sync info kept")));
    }

    // Planted-bug: own() not called, or the second account counted as "me"
    void ownAccounts()
    {
        QVERIFY(line("accounts: ").endsWith(QLatin1String("accounts: me and me2")));
        QVERIFY(line("keys for device_id").contains(QLatin1String("user_id=me")));
        // the own local part where it stands alone
        QVERIFY(line("secrets: collection").contains(QLatin1String(", me logged in")));
        QVERIFY(line("secrets: collection").contains(QLatin1String("collection rustrx-me ready")));
    }

    // Planted-bug: the user pattern without %40/%3A, or the room pattern
    // without %21: the ID in a URL is left
    void idInsideUrl()
    {
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("GET https://hs.example.com/_matrix/client/v3/profile/%40eve%3Aexample.com/displayname"), {}),
                 QStringLiteral("GET https://server2/_matrix/client/v3/profile/user1/displayname"));
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("PUT https://hs.example.com/_matrix/client/v3/rooms/!AbCdEfGhIjKlMnOpQrSt:example.com/state/m.room.name/"), {}),
                 QStringLiteral("PUT https://server2/_matrix/client/v3/rooms/room1/state/m.room.name/"));
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("redact https://example.com/_matrix/client/v3/rooms/%21r0000000000000000000000%3Aexample.com/redact/%24e1111111111111111111/t1"), {}),
                 QStringLiteral("redact https://server1/_matrix/client/v3/rooms/room1/redact/event1/t1"));
    }

    // The native calls' MatrixRTC member IDs: a user's device after the
    // user, and in the call's slot label. Planted-bug: drop the member pass
    // (the devices stay readable); let it take a placeholder (user1:server1
    // turns into user1:device1) or a path word (idInsideUrl's displayname)
    void callMemberDevices()
    {
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("joining as @eve:example.com:ABCDEFGHIJ (@eve:example.com/ABCDEFGHIJ, transport) "
                                                         "[!AbCdEfGhIjKlMnOpQrSt:example.com/m.call#room/ABCDEFGHIJ] "
                                                         "+[\"@bob:example.com:KLMNOPQRST\"]"), {}),
                 QStringLiteral("joining as user1:device1 (user1/device1, transport) [room1/m.call#room/device1] +[\"user2:device2\"]"));
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("me @me:example.com:QWERTYUIOP"), { QStringLiteral("@me:example.com") }),
                 QStringLiteral("me me:device1"));
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("user2:server1 and a user:ABCDEFGH"), {}),
                 QStringLiteral("user2:server1 and a user:ABCDEFGH"));
        // the media attach's device=, and the crypto store's devices by user
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("attaching user=@eve:example.com device=ABCDEFGHIJ focus"), {}),
                 QStringLiteral("attaching user=user1 device=device1 focus"));
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("missing_devices_by_user={\"@eve:example.com\": {\"ABCDEFGHIJ\", \"KLMNOPQRST\"}}"), {}),
                 QStringLiteral("missing_devices_by_user={\"user1\": {\"device1\", \"device2\"}}"));
    }

    // A call membership's state key, "_@user:server_DEVICE_m.call" (review
    // 12): the "@" after "_" is a user too, and the device after it goes.
    // Planted-bug: the user rule's lookbehind refuses "_" (the user and the
    // server stay readable); the state-key device pass dropped.
    void callMembershipStateKeys()
    {
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("state key _@alice:example.org_ABCDEFGHIJ_m.call sent"), {}),
                 QStringLiteral("state key _user1_device1_m.call sent"));
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("_@me:example.com_YOaRcACCI0_m.call"), { QStringLiteral("@me:example.com") }),
                 QStringLiteral("_me_device1_m.call"));
    }

    // Planted-bug: a server pattern that eats a trailing dot or comma, or
    // a sigil that must have a space before it
    void idNextToPunctuation()
    {
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("from (@eve:example.com), to @eve:example.com. and \"@eve:example.com\";"), {}),
                 QStringLiteral("from (user1), to user1. and \"user1\";"));
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("rooms=[!AbCdEfGhIjKlMnOpQrStUv,!AbCdEfGhIjKlMnOpQrStUv]"), {}),
                 QStringLiteral("rooms=[room1,room1]"));
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("event=$AbCdEfGhIjKlMnOpQrStUv: gone"), {}),
                 QStringLiteral("event=event1: gone"));
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("room=!AbCdEfGhIjKlMnOpQrStUv:12 left"), {}),
                 QStringLiteral("room=room1:12 left"));
    }

    // Planted-bug: drop any one of the passes (paths, e-mail, IPs, the
    // name-ish keys, the chat trace's row, the bare server pass): its
    // originals survive
    void nothingOriginalSurvives()
    {
        const QStringList originals = {
            "QwErTyUiOpAsDfGhJkLzXcVbNm", "LegacyRoomOpaq", "friends-example", "home-example", "other-example",
            "carol.w", "dave_99", "me-fixture", "second-own", "EvEnTiDaBcDeFg", "MeDiAiD", "FIXTUREDEV1",
            "OTHERDEVICE2", "THIRDDEVICE3", "192.168", "2a02", "fd00", "alice.fixture", "mail-example",
            "151", "4915123456789", "defaultuser", "Camera", "20261201_120000", "Holiday", "Documents",
            "report-final", "plans", "Winterbott", "Carol W", "Garden Club", "garden-club", "FOURTHDEVICE4", "Secret garden", "fixture-room", "SecondAccountRoomOpaque", "via=chat",
        };
        for (const QString &o : originals)
            QVERIFY2(!m_out.contains(o, Qt::CaseInsensitive), qPrintable(o + " survived"));
        // what took their places
        QVERIFY(line("candidate").contains(QLatin1String("candidate [ip] typ host, [ip] typ host, relay [ip]")));
        QVERIFY(line("profile: contact").endsWith(QLatin1String("contact [email], phone [phone]")));
        QVERIFY(line("threepid").endsWith(QLatin1String("msisdn=\"[phone]\"")));
        QVERIFY(line("share: sending").contains(QLatin1String("sending [file].jpg to the room")));
        QVERIFY(line("I open ").endsWith(QLatin1String("open [file].pdf")));
        QVERIFY(line("save: placed").endsWith(QLatin1String("placed [file].odt")));
        // a device named by a longer key, readers' names, the unread
        // counts' room names (seen in a real log of the jp26)
        QVERIFY(line("Mismatch in the device keys").endsWith(QLatin1String("device_id=\"device2\" device_key_user=\"user4\" device_key_device_id=\"device4\"")));
        QVERIFY(line("RRTEST").contains(QLatin1String("rb=[\"[cut]\", \"[cut]\"] OWNREAD")));
        QVERIFY(line("counts rooms=").endsWith(QLatin1String("rooms=[cut]:nc0/hc0/nu3/nn0 [cut]:nc1/hc0/nu20/nn1 [cut]:nc0/hc0/nu2/nn0")));
        // the chat trace's row text (seen in a real log of the C2)
        QVERIFY(line("chatpos:").contains(QLatin1String("top=16 \"[cut]\" bot=2 status=active")));
        QVERIFY(line("profile display_name").endsWith(QLatin1String("display_name: Some(\"[cut]\") topic=\"[cut]\"")));
    }

    // Planted-bug: the IPv6 pattern without its "::" rule (eats the
    // times), or a server pattern without the dot rule (eats rustrx::core)
    void restStaysAsItWas()
    {
        const QStringList in = m_sample.split(QLatin1Char('\n'));
        for (int i = 0; i < in.size(); ++i)
            QCOMPARE(m_lines.at(i).left(24), in.at(i).left(24));
        for (const char *same : { "kb: status=2", "RoomPage.qml:465:13: QML : Binding loop", "startup: 2 accounts",
                                  "session restored ms=212", "push rules of the account", "perf: startup main",
                                  "perf: room_open", "listen_to_updates_task", "sdk 0.20.0", "tokens refreshed",
                                  "effect $1", "Internal server error" }) {
            const QString l = line(QLatin1String(same));
            QVERIFY2(!l.isEmpty(), same);
            QVERIFY2(in.contains(l), qPrintable(QStringLiteral("changed: ") + l));
        }
        // matrix.org stays recognisable; the server it was not is numbered
        QVERIFY(line("preview host=").endsWith(QLatin1String("server=matrix.org")));
        QVERIFY(line("client: building").contains(QLatin1String("server=https://server")));
        QVERIFY(line("error sending request").contains(QLatin1String("?[cut]): timeout")));
    }

    // Planted-bug: the numbering kept across calls (a static Names)
    void eachLogCountsFromOne()
    {
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("@x:a.example"), {}), QStringLiteral("user1"));
        QCOMPARE(LogAnonymiser::anonymise(QStringLiteral("@y:a.example"), {}), QStringLiteral("user1"));
    }

    // three logs' worth (about 3 MB), as it runs on the phone's GUI thread
    void bigLog()
    {
        QString big;
        while (big.size() < 3 * 1024 * 1024)
            big += m_sample;
        QElapsedTimer t;
        t.start();
        const QString out = LogAnonymiser::anonymise(big, kOwn);
        qInfo() << "3 MB in" << t.elapsed() << "ms";
        QVERIFY(!out.contains(QLatin1String("friends-example")));
    }
};

QTEST_GUILESS_MAIN(TestLogAnonymiser)
#include "tst_loganonymiser.moc"
