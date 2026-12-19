// SPDX-License-Identifier: GPL-3.0-or-later
// The push connector's choices (UnifiedPush.cpp, audit 0.8.4 IPC2 and
// IPC3), on a private bus as the session bus: the distributor by its exact
// name, kept once chosen (across a logout too), another one only offered;
// and the connector's name held by an app that cannot prove it is a
// Rustrx: push paused, on disk for the stand-in, until the name is free.
// And a registration the distributor drops (Unregistered, e.g. another
// push server chosen in Foghorn): the pusher removed, the stand-in
// meanwhile, asked again once, never in a loop; a changed endpoint
// replaces the pusher.
#include "UnifiedPush.h"
#include "Keys.h"
#include "NameProof.h"

#include <QDBusConnection>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>
#include "privatebus.h"

#include <cstdio>

// holds a name and answers every proof wrongly
class WrongProof : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "net.mowerk.harbour_rustrx.Proof")
public slots:
    Q_SCRIPTABLE QString proveName(const QString &, const QString &) { return QString(64, QLatin1Char('a')); }
};

// a distributor on the bus: counts Register, answers as told
class FakeDistributor : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.unifiedpush.Distributor2")
public:
    QStringList tokens;
    QStringList unregistered;
    bool accept = true;
public slots:
    QVariantMap Register(const QVariantMap &args)
    {
        tokens << args.value("token").toString();
        if (accept)
            return { { "success", QStringLiteral("REGISTRATION_SUCCEEDED") } };
        return { { "success", QStringLiteral("REGISTRATION_FAILED") }, { "reason", QStringLiteral("ACTION_REQUIRED") } };
    }
    QVariantMap Unregister(const QVariantMap &args)
    {
        unregistered << args.value("token").toString();
        return QVariantMap();
    }
};

class TestUnifiedPush : public QObject
{
    Q_OBJECT
    QProcess m_daemon;
    QTemporaryDir m_dir;

    QVariantMap state(const QString &dir) const
    {
        QFile f(dir + QLatin1Char('/') + QLatin1String(Keys::kPushStateFile));
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object().toVariantMap() : QVariantMap();
    }
    QString dir(const char *name) const
    {
        const QString d = m_dir.path() + QLatin1Char('/') + QLatin1String(name);
        QDir().mkpath(d);
        return d;
    }
    void write(const QString &dir, const QByteArray &json) const
    {
        QFile f(dir + QLatin1Char('/') + QLatin1String(Keys::kPushStateFile));
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(json);
    }
    // the endpoints of the core commands `cmd` sent
    static QStringList sent(const QSignalSpy &spy, const char *cmd, const char *key = "endpoint")
    {
        QStringList out;
        for (const QList<QVariant> &call : spy) {
            const QVariantMap c = call.value(0).toMap();
            if (c.value("cmd").toString() == QLatin1String(cmd))
                out << c.value(key).toString();
        }
        return out;
    }
    // the fake distributor on its own connection, by Foghorn's name
    FakeDistributor *m_fake = nullptr;
    void startFake()
    {
        QDBusConnection c = QDBusConnection::connectToBus(QString::fromLocal8Bit(qgetenv("DBUS_SESSION_BUS_ADDRESS")),
                                                          QStringLiteral("fake"));
        m_fake = new FakeDistributor;
        QVERIFY(c.registerObject(QString::fromLatin1(Keys::kDistributorPath), m_fake, QDBusConnection::ExportAllSlots));
        QVERIFY(c.registerService(QString::fromLatin1(Keys::kDistributorFoghorn)));
    }
    void stopFake()
    {
        QDBusConnection::disconnectFromBus(QStringLiteral("fake"));
        delete m_fake;
        m_fake = nullptr;
    }
    static const char *const kLive;

private slots:
    void initTestCase()
    {
        QByteArray address;
        START_PRIVATE_BUS(m_daemon, address);
        // before the first sessionBus(): UnifiedPush's bus is this one
        qputenv("DBUS_SESSION_BUS_ADDRESS", address);
        QVERIFY(QDBusConnection::sessionBus().isConnected());
    }
    // a failed test leaves no fake distributor or woken flag to the next
    void cleanup()
    {
        if (m_fake)
            stopFake();
        UnifiedPush::setWoken(false);
    }
    void cleanupTestCase()
    {
        stopPrivateBus(m_daemon);
    }

    // Planted-bug: the suffix match back (endsWith "Foghorn"), or the pin
    // ignored, or a new distributor taken without asking
    void choice()
    {
        const QString foghorn = QStringLiteral("org.unifiedpush.Distributor.Foghorn");
        const QString fake = QStringLiteral("org.unifiedpush.Distributor.XFoghorn");
        const QString other = QStringLiteral("org.unifiedpush.Distributor.Other");
        QString offer;
        QCOMPARE(UnifiedPush::chooseDistributor({ fake, foghorn }, QString(), &offer), foghorn);
        QCOMPARE(UnifiedPush::chooseDistributor({ foghorn, fake }, QString(), &offer), foghorn);
        QCOMPARE(offer, QString());
        // no Foghorn: the first by name, never one by its suffix
        QCOMPARE(UnifiedPush::chooseDistributor({ other, fake }, QString()), other);
        QCOMPARE(UnifiedPush::chooseDistributor({ QStringLiteral("org.unifiedpush.Distributor."), QStringLiteral("org.example.Foghorn") }, QString()),
                 QString());
        // the one chosen before stays, Foghorn there or not
        QCOMPARE(UnifiedPush::chooseDistributor({ foghorn, other }, other, &offer), other);
        QCOMPARE(offer, QString());
        // gone: none, and the new one offered
        QCOMPARE(UnifiedPush::chooseDistributor({ fake, foghorn }, other, &offer), QString());
        QCOMPARE(offer, foghorn);
        QCOMPARE(UnifiedPush::chooseDistributor({}, other, &offer), QString());
        QCOMPARE(offer, QString());
    }

    // Only an HTTP answer decides the gateway; none at all (a network or
    // TLS error) is asked again (audit NET-11). Planted-bug: no answer
    // taken as "not a Matrix gateway", the common one at once (as before).
    void gatewayByTheProbesAnswer()
    {
        const QString probe = QStringLiteral("https://ntfy.example.org/_matrix/push/v1/notify");
        const QString common = QString::fromLatin1(Keys::kCommonGateway);
        QCOMPARE(UnifiedPush::gatewayFor(true, "{\"unifiedpush\":{\"gateway\":\"matrix\"}}", probe), probe);
        QCOMPARE(UnifiedPush::gatewayFor(true, "not found", probe), common);
        QCOMPARE(UnifiedPush::gatewayFor(true, "{\"unifiedpush\":{\"gateway\":\"other\"}}", probe), common);
        QCOMPARE(UnifiedPush::gatewayFor(true, QByteArray(), probe), common);
        QCOMPARE(UnifiedPush::gatewayFor(false, QByteArray(), probe), QString());
        // a body without a status line (no HTTP) decides nothing either
        QCOMPARE(UnifiedPush::gatewayFor(false, "{\"unifiedpush\":{\"gateway\":\"matrix\"}}", probe), QString());
    }

    // Planted-bug: loggedOut() forgets the pin (a new distributor after a
    // logout would be taken unasked)
    void pinnedOnceAndKept()
    {
        QDBusConnection distributor = QDBusConnection::connectToBus(QString::fromLocal8Bit(qgetenv("DBUS_SESSION_BUS_ADDRESS")),
                                                                    QStringLiteral("distributor"));
        const QString other = QStringLiteral("org.unifiedpush.Distributor.Other");
        QVERIFY(distributor.registerService(other));
        const QString d = dir("pin");
        {
            UnifiedPush up(d);
            QTRY_VERIFY_WITH_TIMEOUT(up.lookedUp(), 5000);
            QCOMPARE(up.distributor(), other);
            QCOMPARE(up.pinned(), other);
            QCOMPARE(state(d).value("distributor").toString(), other);
            up.loggedOut();
            QCOMPARE(state(d).value("distributor").toString(), other);
        }
        // Other gone, Foghorn there: not taken, offered
        QVERIFY(distributor.unregisterService(other));
        QVERIFY(distributor.registerService(QStringLiteral("org.unifiedpush.Distributor.Foghorn")));
        {
            UnifiedPush up(d);
            QTRY_VERIFY_WITH_TIMEOUT(up.lookedUp(), 5000);
            QCOMPARE(up.distributor(), QString());
            QVERIFY(!up.available());
            QCOMPARE(up.offered(), QStringLiteral("org.unifiedpush.Distributor.Foghorn"));
            // only the name offered is taken
            up.useDistributor(QStringLiteral("org.unifiedpush.Distributor.Fake"));
            QCOMPARE(up.distributor(), QString());
            up.useDistributor(QStringLiteral("org.unifiedpush.Distributor.Foghorn"));
            QCOMPARE(up.distributor(), QStringLiteral("org.unifiedpush.Distributor.Foghorn"));
            QCOMPARE(up.offered(), QString());
            QCOMPARE(state(d).value("distributor").toString(), QStringLiteral("org.unifiedpush.Distributor.Foghorn"));
        }
        QDBusConnection::disconnectFromBus(QStringLiteral("distributor"));
    }

    // Planted-bug: exportConnector only logs a taken name (the squatter
    // gets the pushes and Rustrx still says active, IPC2)
    void squattedConnectorPausesPush()
    {
        QDBusConnection squatter = QDBusConnection::connectToBus(QString::fromLocal8Bit(qgetenv("DBUS_SESSION_BUS_ADDRESS")),
                                                                 QStringLiteral("squatter"));
        WrongProof wrong;
        QVERIFY(squatter.registerObject(QString::fromLatin1(Keys::kProofPath), &wrong, QDBusConnection::ExportScriptableSlots));
        QVERIFY(squatter.registerService(QString::fromLatin1(UnifiedPush::kConnectorName)));
        const QString d = dir("squat");
        // as if push had been working
        QFile f(d + QLatin1Char('/') + QLatin1String(Keys::kPushStateFile));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{\"enabled\":true,\"pusherSet\":true,\"endpoint\":\"https://push.example.org/x\",\"token\":\"t\"}");
        f.close();
        QVERIFY(UnifiedPush::activeOnDisk(d));
        {
            UnifiedPush up(d);
            QVERIFY(!up.exportConnector());
            QTRY_VERIFY_WITH_TIMEOUT(up.blocked(), 5000);
            QVERIFY(!up.active());
            QVERIFY(UnifiedPush::blockedOnDisk(d));
            QVERIFY(!UnifiedPush::activeOnDisk(d));
            // the block outlives a logout, as the stand-in needs it
            up.loggedOut();
            QVERIFY(UnifiedPush::blockedOnDisk(d));
        }
        // the name free again: taken, the block gone
        QVERIFY(squatter.unregisterService(QString::fromLatin1(UnifiedPush::kConnectorName)));
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            QVERIFY(!up.blocked());
            QVERIFY(!UnifiedPush::blockedOnDisk(d));
        }
        QDBusConnection::disconnectFromBus(QStringLiteral("squatter"));
    }

    // Push off: the connector's name is not looked into, and a block left
    // from an earlier look goes. Planted-bug: takeConnector checks with push off.
    void pushOffChecksNothing()
    {
        QDBusConnection squatter = QDBusConnection::connectToBus(QString::fromLocal8Bit(qgetenv("DBUS_SESSION_BUS_ADDRESS")),
                                                                 QStringLiteral("squatter2"));
        // the test before left the name with this process
        QDBusConnection::sessionBus().unregisterService(QString::fromLatin1(UnifiedPush::kConnectorName));
        WrongProof wrong;
        QVERIFY(squatter.registerObject(QString::fromLatin1(Keys::kProofPath), &wrong, QDBusConnection::ExportScriptableSlots));
        QVERIFY(squatter.registerService(QString::fromLatin1(UnifiedPush::kConnectorName)));
        const QString d = dir("off");
        QFile f(d + QLatin1Char('/') + QLatin1String(Keys::kPushStateFile));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{\"blocked\":true,\"enabled\":false}");
        f.close();
        {
            UnifiedPush up(d);
            QVERIFY(!up.exportConnector());
            QTest::qWait(500);
            QVERIFY(!up.blocked());
            QVERIFY(!UnifiedPush::blockedOnDisk(d));
            // switched on: now it is looked into
            up.setEnabled(true);
            QTRY_VERIFY_WITH_TIMEOUT(up.blocked(), 5000);
        }
        QDBusConnection::disconnectFromBus(QStringLiteral("squatter2"));
    }

    // A free name the bus does not let Rustrx own (the C2 without a
    // distributor: no UnifiedPush permission, ServiceUnknown) is no squat,
    // and an old block from that goes. On a bus of its own that refuses
    // the name, in a child process (UnifiedPush's bus is the session bus).
    // Planted-bug: a free name that cannot be had counts as squatted.
    void aNameThatCannotBeOwnedIsNoSquat()
    {
        QTemporaryDir conf;
        QFile c(conf.path() + QStringLiteral("/bus.conf"));
        QVERIFY(c.open(QIODevice::WriteOnly));
        c.write("<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\" "
                "\"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n<busconfig><type>session</type>"
                "<listen>unix:tmpdir=/tmp</listen><auth>EXTERNAL</auth><policy context=\"default\">"
                "<allow send_destination=\"*\" eavesdrop=\"true\"/><allow eavesdrop=\"true\"/><allow own=\"*\"/>"
                "<deny own=\"org.unifiedpush.Connector.rustrx\"/></policy></busconfig>\n");
        c.close();
        QProcess daemon;
        daemon.start(QStringLiteral("dbus-daemon"), { QStringLiteral("--config-file=") + c.fileName(), QStringLiteral("--nofork"),
                                                     QStringLiteral("--print-address") });
        QVERIFY(daemon.waitForStarted(3000));
        QTRY_VERIFY_WITH_TIMEOUT(daemon.canReadLine(), 5000);
        const QString address = QString::fromLatin1(daemon.readLine().trimmed());
        const QString d = dir("unowned");
        QFile f(d + QLatin1Char('/') + QLatin1String(Keys::kPushStateFile));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{\"blocked\":true,\"enabled\":true}");
        f.close();
        QProcess child;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("DBUS_SESSION_BUS_ADDRESS"), address);
        env.insert(QStringLiteral("UNIFIEDPUSH_CHILD"), d);
        child.setProcessEnvironment(env);
        child.start(QCoreApplication::applicationFilePath(), QStringList());
        QVERIFY(child.waitForFinished(15000));
        QCOMPARE(child.readAllStandardOutput().trimmed(), QByteArray("blocked 0"));
        QVERIFY(!UnifiedPush::blockedOnDisk(d));
        daemon.terminate();
        daemon.waitForFinished(3000);
    }

    // The distributor drops the registration while the app runs, through
    // the connector's D-Bus object. Planted-bugs: the pusher left on the
    // homeserver (the code before); push still counted as registered (no
    // stand-in); no new registration; one per Unregistered (a loop with a
    // distributor that keeps refusing); a re-login asking again.
    void droppedRegistrationFallsBackAndAsksOnce()
    {
        startFake();
        const QString d = dir("dropped");
        write(d, kLive);
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            QSignalSpy commands(&up, &UnifiedPush::command);
            up.loggedIn();
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens, QStringList{ QStringLiteral("t1") }, 5000);
            QVERIFY(up.registered());
            QVERIFY(UnifiedPush::activeOnDisk(d));
            // Unregistered over the bus, from the distributor's connection
            QDBusMessage call = QDBusMessage::createMethodCall(QString::fromLatin1(UnifiedPush::kConnectorName),
                    QString::fromLatin1(Keys::kConnectorPath), QStringLiteral("org.unifiedpush.Connector2"), QStringLiteral("Unregistered"));
            call << QVariantMap{ { "token", QStringLiteral("t1") } };
            QDBusConnection::connectToBus(QString::fromLocal8Bit(qgetenv("DBUS_SESSION_BUS_ADDRESS")), QStringLiteral("fake"))
                    .asyncCall(call);
            QTRY_VERIFY_WITH_TIMEOUT(!up.registered(), 5000);
            QCOMPARE(sent(commands, "push_remove"), QStringList{ QStringLiteral("https://push.invalid/a") });
            QVERIFY(UnifiedPush::droppedOnDisk(d));
            QVERIFY(!UnifiedPush::activeOnDisk(d));
            QVERIFY(!up.active());
            QCOMPARE(state(d).value("endpoint").toString(), QString());
            // asked again at once, with a new token
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 2, 5000);
            const QString t2 = m_fake->tokens.last();
            QVERIFY(!t2.isEmpty() && t2 != QLatin1String("t1"));
            QVERIFY(!up.refused());
            // dropped again: refused, no more asking (no loop), nor at a re-login
            QVERIFY(UnifiedPush::dispatchUnregistered({ { "token", t2 } }).isEmpty());
            QVERIFY(up.refused());
            QTest::qWait(500);
            up.loggedIn();
            QTest::qWait(500);
            QCOMPARE(m_fake->tokens.size(), 2);
            QVERIFY(UnifiedPush::droppedOnDisk(d));
            // the distributor back on the bus: asked once more
            QDBusConnection fake = QDBusConnection::connectToBus(QString::fromLocal8Bit(qgetenv("DBUS_SESSION_BUS_ADDRESS")),
                                                                 QStringLiteral("fake"));
            QVERIFY(fake.unregisterService(QString::fromLatin1(Keys::kDistributorFoghorn)));
            QVERIFY(fake.registerService(QString::fromLatin1(Keys::kDistributorFoghorn)));
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 3, 5000);
            QTest::qWait(300);
            QCOMPARE(m_fake->tokens.size(), 3);
            // a new endpoint: no longer refused, but the stand-in covers
            // until its pusher is set (a woken process may leave before)
            const QString t3 = m_fake->tokens.last();
            UnifiedPush::dispatchNewEndpoint({ { "token", t3 }, { "endpoint", QStringLiteral("https://push.invalid/b") } });
            QVERIFY(!up.refused());
            QVERIFY(!up.registered());
            QVERIFY(UnifiedPush::droppedOnDisk(d));
            // dropped once more before the pusher is set (the user switched
            // again): a new drop, asked again at once, no refusal
            UnifiedPush::dispatchUnregistered({ { "token", t3 } });
            QVERIFY(!up.refused());
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 4, 5000);
            const QString t4 = m_fake->tokens.last();
            UnifiedPush::dispatchNewEndpoint({ { "token", t4 }, { "endpoint", QStringLiteral("https://push.invalid/b") } });
            up.pusherSet(QStringLiteral("https://push.invalid/b"));
            QVERIFY(up.registered());
            QVERIFY(!UnifiedPush::droppedOnDisk(d));
            QVERIFY(UnifiedPush::activeOnDisk(d));
        }
    }

    // The distributor refuses the new registration by its answer.
    // Planted-bug: a failed Register leaves "waiting" without "refused",
    // or asks again.
    void refusedByTheAnswerStaysOnTheStandIn()
    {
        startFake();
        m_fake->accept = false;
        const QString d = dir("refused");
        write(d, kLive);
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            up.loggedIn();
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 1, 5000);
            UnifiedPush::dispatchUnregistered({ { "token", QStringLiteral("t1") } });
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 2, 5000);
            QTRY_VERIFY_WITH_TIMEOUT(up.refused(), 5000);
            QVERIFY(!up.registered());
            QTest::qWait(500);
            QCOMPARE(m_fake->tokens.size(), 2);
        }
        // the next start asks once
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            QVERIFY(!up.registered());
            up.loggedIn();
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 3, 5000);
            QTest::qWait(500);
            QCOMPARE(m_fake->tokens.size(), 3);
        }
    }

    // Push switched off: Unregistered confirms our own Unregister.
    // Planted-bug: the confirmation taken for a drop (registered again,
    // the stand-in started for push that is off).
    void pushOffConfirmationIsNoDrop()
    {
        startFake();
        const QString d = dir("offconfirm");
        write(d, "{\"enabled\":false,\"token\":\"t1\"}");
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            QSignalSpy commands(&up, &UnifiedPush::command);
            up.loggedIn();
            QTRY_VERIFY_WITH_TIMEOUT(up.lookedUp(), 5000);
            UnifiedPush::dispatchUnregistered({ { "token", QStringLiteral("t1") } });
            QTest::qWait(500);
            QVERIFY(up.registered());
            QVERIFY(!UnifiedPush::droppedOnDisk(d));
            QCOMPARE(m_fake->tokens.size(), 0);
            QCOMPARE(sent(commands, "push_remove"), QStringList());
        }
    }

    // A process woken by the Unregistered is not logged in yet: the pusher
    // goes at its login, it asks once; a later woken process asks never.
    // Planted-bugs: the removal skipped before login (dropPusher's
    // m_loggedIn check); a woken process registering at its start (a loop
    // through D-Bus activation with a refusing distributor).
    void wokenProcessRemovesAtLoginAndAsksOnlyForItsWake()
    {
        startFake();
        UnifiedPush::setWoken(true);
        const QString d = dir("woken");
        write(d, kLive);
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            QSignalSpy commands(&up, &UnifiedPush::command);
            UnifiedPush::dispatchUnregistered({ { "token", QStringLiteral("t1") } });
            QTest::qWait(300);
            QCOMPARE(sent(commands, "push_remove"), QStringList());
            QCOMPARE(m_fake->tokens.size(), 0);
            QCOMPARE(state(d).value("dropEndpoints").toStringList(), QStringList{ QStringLiteral("https://push.invalid/a") });
            up.loggedIn();
            QCOMPARE(sent(commands, "push_remove"), QStringList{ QStringLiteral("https://push.invalid/a") });
            QVERIFY(!state(d).contains("dropEndpoints"));
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 1, 5000);
        }
        {
            // the endpoint for the one new registration came (to a process
            // that left before its pusher was set), the gateway known
            QVariantMap was = state(d);
            QVERIFY(!was.value("token").toString().isEmpty());
            was.insert("endpoint", QStringLiteral("https://push.invalid/n"));
            was.insert("gateway", QStringLiteral("https://push.invalid/_matrix/push/v1/notify"));
            write(d, QJsonDocument(QJsonObject::fromVariantMap(was)).toJson());
            QVERIFY(UnifiedPush::droppedOnDisk(d));
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            QSignalSpy commands(&up, &UnifiedPush::command);
            up.loggedIn();
            QTRY_VERIFY_WITH_TIMEOUT(up.lookedUp(), 5000);
            QTest::qWait(500);
            // no Register at a woken start, but the pusher is set
            QCOMPARE(m_fake->tokens.size(), 1);
            QCOMPARE(sent(commands, "push_set"), QStringList{ QStringLiteral("https://push.invalid/n") });
        }
    }

    // The provider switched without an Unregistered: NewEndpoint with
    // another endpoint replaces the pusher (push_set names the old one,
    // which the core deletes), also when it comes before the login.
    // Planted-bug: the old endpoint not handed to push_set.
    // The backoff for a new endpoint and the liveness window. Planted-bugs:
    // no wait after a renewal, a wait that grows without a cap, a push
    // before the slack (or none at all) counted as the message's.
    void renewBackoffAndPushWindow()
    {
        const qint64 h = 60 * 60 * 1000;
        const qint64 t = 1000 * h;
        QVERIFY(UnifiedPush::renewDue(t, 0, 0));
        QVERIFY(!UnifiedPush::renewDue(t, t - h + 1, 0));
        QVERIFY(UnifiedPush::renewDue(t, t - h, 0));
        QVERIFY(!UnifiedPush::renewDue(t, t - 3 * h, 1));
        QVERIFY(UnifiedPush::renewDue(t, t - 4 * h, 1));
        QVERIFY(!UnifiedPush::renewDue(t, t - 15 * h, 2));
        QVERIFY(UnifiedPush::renewDue(t, t - 16 * h, 2));
        QVERIFY(!UnifiedPush::renewDue(t, t - 23 * h, 3));
        QVERIFY(UnifiedPush::renewDue(t, t - 24 * h, 3));
        QVERIFY(UnifiedPush::renewDue(t, t - 24 * h, 40));
        QVERIFY(!UnifiedPush::pushedFor(t, 0));
        QVERIFY(UnifiedPush::pushedFor(t, t - Keys::kPushSlackMs));
        QVERIFY(!UnifiedPush::pushedFor(t, t - Keys::kPushSlackMs - 1));
        QVERIFY(UnifiedPush::pushedFor(t, t + Keys::kPushWaitMs));
        // Planted-bugs: the catch-up after the login counted, two checks at
        // once, misses counted closer than the gap
        QVERIFY(!UnifiedPush::livenessDue(t, t - Keys::kPushSettleMs + 1, 0, false));
        QVERIFY(UnifiedPush::livenessDue(t, t - Keys::kPushSettleMs, 0, false));
        QVERIFY(!UnifiedPush::livenessDue(t, t - h, 0, true));
        QVERIFY(!UnifiedPush::livenessDue(t, t - h, t - Keys::kPushMissGapMs + 1, false));
        QVERIFY(UnifiedPush::livenessDue(t, t - h, t - Keys::kPushMissGapMs, false));
    }

    // The distributor refuses the new registration a renewal asks for: no
    // endpoint, the old registration kept until a new endpoint comes (not
    // dropped, not refused), and the next start asks again with the new
    // token. Planted-bugs: the refusal taken as a drop, the token lost.
    void renewalRefusedAsksAgainAtTheNextStart()
    {
        startFake();
        m_fake->accept = false;
        const QString d = dir("renew-refused");
        write(d, kLive);
        QString t2;
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            up.loggedIn();
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 1, 5000);
            up.pusherChecked(QStringLiteral("https://push.invalid/a"), false);
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 2, 5000);
            t2 = m_fake->tokens.last();
            QTRY_VERIFY_WITH_TIMEOUT(up.status().startsWith(QLatin1String("register failed")), 5000);
            QVERIFY(!up.refused());
            QVERIFY(up.registered());
            QVERIFY(!up.active());
            QCOMPARE(state(d).value("token").toString(), t2);
            QCOMPARE(state(d).value("staleToken").toString(), QStringLiteral("t1"));
            QVERIFY(m_fake->unregistered.isEmpty());
        }
        m_fake->accept = true;
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            up.loggedIn();
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 3, 5000);
            QCOMPARE(m_fake->tokens.last(), t2);
            UnifiedPush::dispatchNewEndpoint({ { "token", t2 }, { "endpoint", QStringLiteral("https://push.invalid/r") } });
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->unregistered, QStringList{ QStringLiteral("t1") }, 5000);
        }
    }

    // The homeserver dropped the pusher (the gateway refused a dead
    // endpoint): a new registration with a new token, not the dead
    // endpoint again; the old token's Unregistered is no drop; the new
    // endpoint's pusher replaces the old one; once per start, and the
    // backoff across starts. Planted-bugs: push_set with the old endpoint,
    // the same token, the old Unregistered taken as a drop, a second
    // renewal in the same start or the next.
    void missingPusherAsksForANewEndpoint()
    {
        startFake();
        const QString d = dir("renew");
        write(d, kLive);
        QString t2;
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            QSignalSpy commands(&up, &UnifiedPush::command);
            up.loggedIn();
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens, QStringList{ QStringLiteral("t1") }, 5000);
            up.pusherChecked(QStringLiteral("https://push.invalid/a"), false);
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 2, 5000);
            // the old registration stays until the new endpoint is in (a
            // Register for it still on its way would bring it back)
            QVERIFY(m_fake->unregistered.isEmpty());
            t2 = m_fake->tokens.last();
            QVERIFY(!t2.isEmpty() && t2 != QLatin1String("t1"));
            QCOMPARE(sent(commands, "push_set"), QStringList());
            QVERIFY(!up.active());
            QVERIFY(!UnifiedPush::activeOnDisk(d));
            QCOMPARE(state(d).value("renewals").toInt(), 1);
            // the distributor confirms the old one's end: not ours any more
            UnifiedPush::dispatchUnregistered({ { "token", QStringLiteral("t1") } });
            QVERIFY(up.registered());
            QVERIFY(!UnifiedPush::droppedOnDisk(d));
            // the new endpoint (another host: its gateway is asked first)
            UnifiedPush::dispatchNewEndpoint({ { "token", t2 }, { "endpoint", QStringLiteral("https://push.invalid/b") } });
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->unregistered, QStringList{ QStringLiteral("t1") }, 5000);
            QVERIFY(!state(d).contains("staleToken"));
            QTRY_COMPARE_WITH_TIMEOUT(sent(commands, "push_set"), QStringList{ QStringLiteral("https://push.invalid/b") }, 60000);
            QCOMPARE(sent(commands, "push_set", "old"), QStringList{ QStringLiteral("https://push.invalid/a") });
            up.pusherSet(QStringLiteral("https://push.invalid/b"));
            QVERIFY(up.active());
            // dropped again in the same start: the endpoint set again, no new one
            up.pusherChecked(QStringLiteral("https://push.invalid/b"), false);
            QTRY_COMPARE_WITH_TIMEOUT(sent(commands, "push_set").size(), 2, 5000);
            QCOMPARE(sent(commands, "push_set").last(), QStringLiteral("https://push.invalid/b"));
            up.pusherSet(QStringLiteral("https://push.invalid/b"));
            QTest::qWait(300);
            QCOMPARE(m_fake->tokens.size(), 2);
            QCOMPARE(m_fake->unregistered.size(), 1);
        }
        // the next start within the backoff: set again, no new endpoint
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            QSignalSpy commands(&up, &UnifiedPush::command);
            up.loggedIn();
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 3, 5000);
            QCOMPARE(m_fake->tokens.last(), t2);
            up.pusherChecked(QStringLiteral("https://push.invalid/b"), false);
            QTRY_COMPARE_WITH_TIMEOUT(sent(commands, "push_set"), QStringList{ QStringLiteral("https://push.invalid/b") }, 5000);
            QTest::qWait(300);
            QCOMPARE(m_fake->unregistered.size(), 1);
            QCOMPARE(m_fake->tokens.size(), 3);
        }
    }

    // A channel that died behind a pusher the homeserver keeps: notifying messages without any
    // push, three in a row, ask for a new endpoint; any push ends the row.
    // Planted-bugs: a renewal at the first miss, a push not resetting the
    // row, a renewal while push is not active.
    void notifyingMessagesWithoutPushRenew()
    {
        startFake();
        const QString d = dir("liveness");
        write(d, kLive);
        UnifiedPush up(d);
        QVERIFY(up.exportConnector());
        up.loggedIn();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens, QStringList{ QStringLiteral("t1") }, 5000);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        up.livenessChecked(now);
        up.livenessChecked(now);
        // a push (counts only) ends the row
        UnifiedPush::dispatchMessage({ { "token", QStringLiteral("t1") }, { "message", QByteArray("{}") } });
        const qint64 later = QDateTime::currentMSecsSinceEpoch() + Keys::kPushSlackMs + 10000;
        up.livenessChecked(later);
        up.livenessChecked(later + 1000);
        QTest::qWait(300);
        QVERIFY(m_fake->unregistered.isEmpty());
        // the messages around a push count as pushed, and end the row too
        up.livenessChecked(now - 1000);
        up.livenessChecked(later);
        up.livenessChecked(later + 1000);
        QTest::qWait(300);
        QVERIFY(m_fake->unregistered.isEmpty());
        QCOMPARE(m_fake->tokens.size(), 1);
        // the third in a row: a new endpoint, then the old registration goes
        up.livenessChecked(later + 2000);
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 2, 5000);
        QVERIFY(m_fake->tokens.last() != QLatin1String("t1"));
        UnifiedPush::dispatchNewEndpoint({ { "token", m_fake->tokens.last() }, { "endpoint", QStringLiteral("https://push.invalid/n") } });
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->unregistered, QStringList{ QStringLiteral("t1") }, 5000);
        // not active meanwhile: no more counting, no second renewal
        up.livenessChecked(later + 3000);
        up.livenessChecked(later + 4000);
        up.livenessChecked(later + 5000);
        QTest::qWait(300);
        QCOMPARE(m_fake->tokens.size(), 2);
    }

    // A push with counts only (a room read in another client) is told
    // apart from a message's: a paused sync wakes for it, so the read
    // room's notification goes at once (2026-12-17). Planted-bugs: countsPushed
    // for a message's push too; none for counts only.
    void countsOnlyPushIsToldApart()
    {
        startFake();
        const QString d = dir("counts");
        write(d, kLive);
        UnifiedPush up(d);
        QVERIFY(up.exportConnector());
        up.loggedIn();
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens, QStringList{ QStringLiteral("t1") }, 5000);
        QSignalSpy counts(&up, &UnifiedPush::countsPushed);
        QSignalSpy pushed(&up, &UnifiedPush::pushed);
        UnifiedPush::dispatchMessage({ { "token", QStringLiteral("t1") },
                                       { "message", QByteArray(R"({"notification":{"counts":{"unread":0}}})") } });
        QCOMPARE(counts.size(), 1);
        QCOMPARE(pushed.size(), 0);
        UnifiedPush::dispatchMessage({ { "token", QStringLiteral("t1") },
                                       { "message", QByteArray(R"({"notification":{"room_id":"!r:x","event_id":"$e","counts":{"unread":1}}})") } });
        QCOMPARE(counts.size(), 1);
        QCOMPARE(pushed.size(), 1);
        // another app's token: neither
        UnifiedPush::dispatchMessage({ { "token", QStringLiteral("other") }, { "message", QByteArray("{}") } });
        QCOMPARE(counts.size(), 1);
        QCOMPARE(pushed.size(), 1);
    }

    // The pusher found missing before the distributor's lookup is in (a
    // start right after another Rustrx): the renewal waits for it instead
    // of setting the dead endpoint again. Planted-bug: the old endpoint's
    // push_set before the lookup, or a Register for the old token first.
    void missingPusherBeforeTheLookupWaits()
    {
        startFake();
        const QString d = dir("renew-early");
        write(d, kLive);
        UnifiedPush up(d);
        QVERIFY(up.exportConnector());
        QSignalSpy commands(&up, &UnifiedPush::command);
        up.loggedIn();
        up.pusherChecked(QStringLiteral("https://push.invalid/a"), false);
        QCOMPARE(sent(commands, "push_set"), QStringList());
        QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 1, 5000);
        QVERIFY(m_fake->tokens.first() != QLatin1String("t1"));
        QTest::qWait(300);
        QCOMPARE(sent(commands, "push_set"), QStringList());
        QCOMPARE(m_fake->tokens.size(), 1);
    }

    // The notification check's push to ourselves (0.9.3 H3): shaped as a
    // homeserver's event_id_only push for our pusher, recognised only by
    // its own made-up room and event, never another push.
    // Planted-bugs: match any event in the test room; take an empty
    // expected id as a match; leave the pushkey out.
    void testPushIsRecognisedAndShaped()
    {
        const QString id = QStringLiteral("$rustrx-push-test-abc");
        const QJsonObject n = QJsonDocument::fromJson(UnifiedPush::testPushBody(id, QStringLiteral("https://push.example/up/xyz")))
                                  .object().value("notification").toObject();
        QCOMPARE(n.value("event_id").toString(), id);
        const QString room = n.value("room_id").toString();
        const QJsonObject device = n.value("devices").toArray().at(0).toObject();
        QCOMPARE(device.value("pushkey").toString(), QStringLiteral("https://push.example/up/xyz"));
        QCOMPARE(device.value("app_id").toString(), QString::fromLatin1(Keys::kInterface));
        QVERIFY(UnifiedPush::isTestPush(room, id, id));
        QVERIFY(!UnifiedPush::isTestPush(room, QStringLiteral("$other"), id));
        QVERIFY(!UnifiedPush::isTestPush(QStringLiteral("!real:example.org"), id, id));
        QVERIFY(!UnifiedPush::isTestPush(room, QString(), QString()));
    }

    void changedEndpointReplacesThePusher()
    {
        startFake();
        const QString d = dir("changed");
        write(d, kLive);
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            QSignalSpy commands(&up, &UnifiedPush::command);
            up.loggedIn();
            QTRY_COMPARE_WITH_TIMEOUT(m_fake->tokens.size(), 1, 5000);
            UnifiedPush::dispatchNewEndpoint({ { "token", QStringLiteral("t1") }, { "endpoint", QStringLiteral("https://push.invalid/b") } });
            QCOMPARE(sent(commands, "push_set"), QStringList{ QStringLiteral("https://push.invalid/b") });
            QCOMPARE(sent(commands, "push_set", "old"), QStringList{ QStringLiteral("https://push.invalid/a") });
            QVERIFY(!up.active());
            up.pusherSet(QStringLiteral("https://push.invalid/b"));
            QVERIFY(up.active());
            QVERIFY(!state(d).contains("oldEndpoint"));
        }
        // before the login (a woken process): the pusher at the login
        {
            UnifiedPush up(d);
            QVERIFY(up.exportConnector());
            QSignalSpy commands(&up, &UnifiedPush::command);
            UnifiedPush::dispatchNewEndpoint({ { "token", QStringLiteral("t1") }, { "endpoint", QStringLiteral("https://push.invalid/c") } });
            QCOMPARE(sent(commands, "push_set"), QStringList());
            up.loggedIn();
            QTRY_COMPARE_WITH_TIMEOUT(sent(commands, "push_set"), QStringList{ QStringLiteral("https://push.invalid/c") }, 5000);
            QCOMPARE(sent(commands, "push_set", "old"), QStringList{ QStringLiteral("https://push.invalid/b") });
        }
    }
};

// push working: endpoint, pusher and the push server's gateway (no probe)
const char *const TestUnifiedPush::kLive = "{\"enabled\":true,\"token\":\"t1\",\"pusherSet\":true,"
        "\"endpoint\":\"https://push.invalid/a\",\"gateway\":\"https://push.invalid/_matrix/push/v1/notify\"}";

// aNameThatCannotBeOwnedIsNoSquat's child: the connector exported on a
// bus that refuses its name, its verdict once the look is over
static int child(const QString &dir)
{
    UnifiedPush up(dir);
    up.exportConnector();
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 3000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    std::printf("blocked %d\n", up.blocked() ? 1 : 0);
    std::fflush(stdout);
    return 0;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QByteArray dir = qgetenv("UNIFIEDPUSH_CHILD");
    if (!dir.isEmpty())
        return child(QString::fromLocal8Bit(dir));
    TestUnifiedPush t;
    return QTest::qExec(&t, argc, argv);
}
#include "tst_unifiedpush.moc"
