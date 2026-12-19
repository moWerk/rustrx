// SPDX-License-Identifier: GPL-3.0-or-later
// src/DevHook.h: the dev D-Bus hook takes the requests the test tooling
// sends (tools/test/*.sh, the call tests' vd.sh) and refuses everything
// else (audit S4). Requests go through JSON as they do in Rustrx::dev.
//
// Each test names the bug it exists to catch ("Planted-bug:"); it was
// trusted only after failing against that bug planted on purpose.
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>
#include "DevHook.h"

class TestDevHook : public QObject
{
    Q_OBJECT

    static constexpr const char *kToken = "0123456789abcdef0123";

    static QString refusal(const char *json, const QString &token = QString::fromLatin1(kToken))
    {
        return DevHook::refusal(QJsonDocument::fromJson(QByteArray(json)).object().toVariantMap(), token);
    }

private slots:
    // Planted-bug: "voip" missing from the kinds (every call test
    // refused); the same for "rtc" (native calls, review 13). Planted-bug: "tab" missing from ui's keys. Planted-bug:
    // "trim" missing from memory's keys (the trim reading refused).
    void theToolingsRequestsPass_data()
    {
        QTest::addColumn<QString>("json");
        for (const char *j : {
                 "{\"quit\":true}",
                 "{\"state\":true}",
                 "{\"rooms\":true}",
                 "{\"memory\":true}",
                 "{\"memory\":true,\"trim\":true}",
                 "{\"ui\":\"activate\"}",
                 "{\"ui\":\"open_room\",\"room_id\":\"!r:example.org\"}",
                 "{\"ui\":\"settings\",\"tab\":\"account\"}",
                 "{\"ui\":\"back\"}",
                 "{\"ui\":\"verify_notice\"}",
                 "{\"ui\":\"show_account\",\"account\":1}",
                 "{\"ui\":\"add_account\",\"token\":\"0123456789abcdef0123\"}",
                 "{\"ui\":\"message_search\",\"term\":\"hello\",\"open\":0}",
                 "{\"ui\":\"room_search\",\"room_id\":\"!r:example.org\",\"term\":\"hello\"}",
                 "{\"ui\":\"show_event\",\"open\":2}",
                 "{\"ui\":\"join_page\",\"term\":\"\"}",
                 "{\"ui\":\"join_page\",\"term\":\"linux\",\"server\":\"example.org\"}",
                 "{\"ui\":\"room_info\",\"room_id\":\"!r:example.org\"}",
                 "{\"ui\":\"room_tags\",\"room_id\":\"!r:example.org\",\"term\":\"work\",\"on\":false}",
                 "{\"ui\":\"tag_filter\",\"term\":\"work\"}",
                 "{\"ui\":\"live_location\",\"room_id\":\"!r:example.org\",\"minutes\":15}",
                 "{\"ui\":\"live_stop\"}",
                 "{\"ui\":\"export_chat\",\"room_id\":\"!r:example.org\",\"on\":false}",
                 "{\"ui\":\"new_media\",\"page\":\"confirm\"}",
                 "{\"ui\":\"new_media\",\"page\":\"add\",\"file\":\"/home/u/Pictures/a.jpg\"}",
                 "{\"ui\":\"crypto_page\",\"page\":\"jump\",\"file\":\"AppTab.qml\",\"key\":\"rule-calls\"}",
                 "{\"ui\":\"crypto_page\",\"page\":\"user\",\"props\":{\"userId\":\"@b:example.org\"}}",
                 "{\"login\":\"password\",\"user\":\"@a:example.org\",\"password\":\"x\",\"homeserver\":\"http://h:1\",\"token\":\"0123456789abcdef0123\"}",
                 "{\"cmd\":\"call_start\",\"room_id\":\"!r:example.org\",\"skip_lobby\":true}",
                 "{\"cmd\":\"refresh_rooms\"}",
                 "{\"cmd\":\"dev_ring\",\"room_id\":\"!r:example.org\"}",
                 "{\"voip\":\"place\",\"room_id\":\"!r:example.org\",\"invitee\":\"@b:example.org\",\"tone\":true}",
                 "{\"voip\":\"answer\",\"tone\":true,\"aec\":false}",
                 "{\"voip\":\"hangup\"}",
                 "{\"voip\":\"status\",\"speaker\":true}",
                 "{\"voip\":\"place\",\"room_id\":\"!r:example.org\",\"invitee\":\"@b:example.org\",\"video\":true,\"pattern\":true}",
                 "{\"voip\":\"answer\",\"camera\":true}",
                 "{\"voip\":\"camera\",\"on\":false}",
                 "{\"voip\":\"switch\"}",
                 "{\"voip\":\"hold\",\"on\":true}",
                 "{\"voip\":\"place\",\"room_id\":\"!r:example.org\",\"invitee\":\"@b:example.org\",\"tone\":true,\"wave\":\"pink-noise\",\"fast\":false}",
                 "{\"voip\":\"answer\",\"aec\":false,\"play_ms\":60,\"queue_ms\":40}",
                 "{\"rtc\":\"direct\",\"room_id\":\"!r:example.org\"}",
                 "{\"rtc\":\"answer\",\"room_id\":\"!r:example.org\"}",
                 "{\"rtc\":\"mute\",\"on\":true}",
                 "{\"rtc\":\"hold\",\"on\":true}",
                 "{\"rtc\":\"hangup\"}",
                 "{\"rtc\":\"status\"}",
             })
            QTest::newRow(j) << QString::fromLatin1(j);
    }
    void theToolingsRequestsPass()
    {
        QFETCH(QString, json);
        QCOMPARE(refusal(json.toLatin1().constData()), QString());
    }

    // Planted-bug: any "cmd" passes (the old refused list missed
    // send_file and get_media). Planted-bug: the keys of a request are
    // not checked (a call_start with a path rides along). Two kinds in
    // one request (dev() would take the first branch) are refused twice:
    // by the kind count and by the key check.
    void everythingElseIsRefused_data()
    {
        QTest::addColumn<QString>("json");
        for (const char *j : {
                 "{}",
                 "{\"cmd\":\"export_keys\",\"path\":\"/tmp/k\"}",
                 "{\"cmd\":\"logout\"}",
                 "{\"cmd\":\"send_file\",\"room_id\":\"!r:example.org\",\"path\":\"/home/x/.config/session.json\"}",
                 "{\"cmd\":\"get_media\",\"dest_dir\":\"/tmp\"}",
                 "{\"cmd\":\"push_set\"}",
                 "{\"cmd\":\"\"}",
                 "{\"cmd\":\"refresh_rooms\",\"path\":\"/tmp/x\"}",
                 "{\"cmd\":\"dev_ring\",\"room_id\":\"!r:example.org\",\"lifetime\":1}",
                 "{\"cmd\":\"call_start\",\"room_id\":\"!r:example.org\",\"path\":\"/tmp/x\"}",
                 "{\"ui\":\"logout\"}",
                 "{\"ui\":\"open_room\",\"url\":\"https://example.org\"}",
                 "{\"voip\":\"transfer\"}",
                 "{\"rtc\":\"ring\"}",
                 "{\"rtc\":\"direct\",\"room_id\":\"!r:example.org\",\"invitee\":\"@b:example.org\"}",
                 "{\"voip\":\"place\",\"room_id\":\"!r:example.org\",\"lifetime\":1}",
                 "{\"quit\":true,\"cmd\":\"logout\"}",
                 "{\"state\":true,\"rooms\":true}",
                 "{\"rooms\":true,\"room_id\":\"!r:example.org\"}",
                 "{\"secret\":true}",
                 "{\"memory\":true,\"path\":\"/tmp/x\"}",
                 "{\"memory\":true,\"rooms\":true}",
             })
            QTest::newRow(j) << QString::fromLatin1(j);
    }
    void everythingElseIsRefused()
    {
        QFETCH(QString, json);
        QVERIFY(!refusal(json.toLatin1().constData()).isEmpty());
    }

    // The two that add an account need the file's text (audit IPC8).
    // Planted-bug: no token check (an empty file, as `touch` makes it,
    // let any caller log in a second account). Planted-bug: "" == ""
    // (an empty file and no token in the request pass).
    void addingAnAccountNeedsTheToken_data()
    {
        QTest::addColumn<QString>("json");
        QTest::addColumn<QString>("token");
        const QString good = QString::fromLatin1(kToken);
        QTest::newRow("add_account, no token") << QStringLiteral("{\"ui\":\"add_account\"}") << good;
        QTest::newRow("login, no token") << QStringLiteral("{\"login\":\"password\",\"user\":\"@a:e\",\"password\":\"x\"}") << good;
        QTest::newRow("wrong token") << QStringLiteral("{\"ui\":\"add_account\",\"token\":\"0123456789abcdef0124\"}") << good;
        QTest::newRow("empty file, empty token") << QStringLiteral("{\"ui\":\"add_account\",\"token\":\"\"}") << QString();
        QTest::newRow("empty file, no token") << QStringLiteral("{\"login\":\"password\"}") << QString();
        QTest::newRow("short file") << QStringLiteral("{\"ui\":\"add_account\",\"token\":\"abc\"}") << QStringLiteral("abc");
    }
    void addingAnAccountNeedsTheToken()
    {
        QFETCH(QString, json);
        QFETCH(QString, token);
        QVERIFY(!refusal(json.toLatin1().constData(), token).isEmpty());
    }

    // the rest needs no token: the tooling's requests with an empty file
    void theRestNeedsNoToken()
    {
        for (const char *j : { "{\"state\":true}", "{\"ui\":\"open_room\",\"room_id\":\"!r:e\"}", "{\"cmd\":\"refresh_rooms\"}", "{\"voip\":\"status\"}" })
            QCOMPARE(refusal(j, QString()), QString());
    }
};

QTEST_GUILESS_MAIN(TestDevHook)
#include "tst_devhook.moc"
