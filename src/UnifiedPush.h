/*
 * Copyright (C) 2026 - Timo Könnecke <github.com/moWerk>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */
#ifndef UNIFIEDPUSH_H
#define UNIFIEDPUSH_H

#include <QDBusAbstractAdaptor>
#include <QObject>
#include <QVariantMap>

class QDBusServiceWatcher;
class QNetworkAccessManager;
class QTimer;

// Push through UnifiedPush (a distributor such as Foghorn on Sailfish OS):
// Rustrx registers as a connector with its own bus name, the distributor
// hands it an endpoint (a push address), the homeserver is told to push
// there through a Matrix push gateway, and a push wakes Rustrx through
// D-Bus activation of that name even when it is closed. The state lives in
// push.json (mode 0600; the endpoint is a secret, never logged or shown).
// docs/PUSH.md has the design.
class UnifiedPush : public QObject
{
    Q_OBJECT
    // a distributor is installed
    Q_PROPERTY(bool available READ available NOTIFY changed)
    // the distributor was looked up (asked without waiting, at start and
    // at each login): until then `available` says nothing
    Q_PROPERTY(bool lookedUp READ lookedUp NOTIFY changed)
    // the user's switch (on unless switched off)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    // the homeserver pushes to us: push replaces the stand-in
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString distributor READ distributor NOTIFY changed)
    // where the gateway is (its host only, for Settings)
    Q_PROPERTY(QString gatewayHost READ gatewayHost NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    // another app holds the connector's name and could not prove it is a
    // Rustrx (audit 0.8.4 IPC2): no registration, no pusher, the stand-in
    // meanwhile; asked again at every start. The same for every account
    Q_PROPERTY(bool blocked READ blocked NOTIFY changed)
    // a distributor other than the one push went through (gone now) is
    // there and waits for the user's yes (IPC3): its name, else ""; and the
    // one before it. Asked once per start, by the app only
    Q_PROPERTY(QString offered READ offered NOTIFY changed)
    Q_PROPERTY(QString pinned READ pinned NOTIFY changed)
    // false while the distributor has dropped a registration (its
    // Unregistered, e.g. after the user switched its push server) and no
    // new endpoint has come: the stand-in meanwhile, push stays chosen.
    // Any account's, as activeOnDisk counts every account
    Q_PROPERTY(bool registered READ registered NOTIFY changed)
    // dropped, and the distributor refused the one new registration this
    // process may ask for: asked again at the next start, or when the
    // distributor comes back on the bus
    Q_PROPERTY(bool refused READ refused NOTIFY changed)
    // the notification check (0.9.3 H3): whether the homeserver has our
    // pusher, as push_check found it: -1 not known (asked, or nothing
    // set), 0 missing, 1 there
    Q_PROPERTY(int pusherFound READ pusherFound NOTIFY changed)

public:
    static const char *const kConnectorName;
    // one per account, each in its account's folder with its own token;
    // the one connector hands each call to the instance it is for
    explicit UnifiedPush(const QString &dataDir, QObject *parent = nullptr);
    ~UnifiedPush();

    // every account's folder with a login: the data folder, accounts/<n>
    static QStringList accountDirs(const QString &dataDir);
    // push.json says push is on and working, for every account: the
    // stand-in is not needed
    static bool activeOnDisk(const QString &dataDir);
    // push is switched on (the same switch for all accounts)
    static bool enabledOnDisk(const QString &dataDir);

    bool available() const { return !m_distributor.isEmpty(); }
    bool lookedUp() const { return m_lookedUp; }
    bool enabled() const { return m_state.value("enabled", true).toBool(); }
    void setEnabled(bool on);
    // "Notifications on this phone" off for this account (SilentAccounts):
    // its registration taken off as with push off, made again when it is
    // on; the push switch itself stays as it is
    void setSilenced(bool on);
    bool silenced() const { return m_silenced; }
    bool active() const;
    QString distributor() const { return m_distributor; }
    QString gatewayHost() const;
    QString status() const { return m_status; }
    bool blocked() const;
    QString offered() const;
    QString pinned() const;
    // the user's yes to the offered distributor, or the "not now"
    Q_INVOKABLE void useDistributor(const QString &name);
    Q_INVOKABLE void declineDistributor();

    // Which distributor of `names` push goes through: the one it went
    // through before (`pinned`) while it is there; with none before,
    // Foghorn by its exact name, else the first by name. With the pinned
    // one gone, none: another (in `offer`) only with the user's yes.
    static QString chooseDistributor(const QStringList &names, const QString &pinned, QString *offer = nullptr);
    // The gateway for the probe's answer: the push server's own (`probe`)
    // when it says it is a Matrix gateway, the common one for any other
    // HTTP answer; "" for none at all (a network or TLS error), which is
    // asked again before the common one is taken (audit NET-11)
    static QString gatewayFor(bool answered, const QByteArray &body, const QString &probe);
    // the data folder's push.json says the connector's name was held by
    // another app at the last look
    static bool blockedOnDisk(const QString &dataDir);
    // some account's registration was dropped by the distributor and push
    // is on: the stand-in covers until a new endpoint comes
    static bool droppedOnDisk(const QString &dataDir);
    // a process woken for a push: it registers again only for the
    // Unregistered that woke it, never at its start (no loop through activation)
    static void setWoken(bool on);
    bool registered() const;
    bool refused() const { return m_refused; }

    // A dead push channel (docs/PUSH.md, "A dead endpoint"): whether a new
    // endpoint may be asked for now, `renewals` asked since the last push
    // came, the last at `renewedAt` (ms; 0 never)
    static bool renewDue(qint64 now, qint64 renewedAt, int renewals);
    // a notifying message the sync saw at `seenAt` counts as pushed when the
    // last push came at `lastPush` (ms; 0 none in this process)
    static bool pushedFor(qint64 seenAt, qint64 lastPush);
    // whether a notifying message at `now` is checked: not in the catch-up
    // after the login, one check at a time, a miss counted per gap at most
    static bool livenessDue(qint64 now, qint64 loggedInAt, qint64 lastMiss, bool checking);
    // the app or the stand-in: the server's own count of a room rose (a
    // message it pushed); with push active its push should come
    void notifyingSeen();
    // its check, kPushWaitMs later (public for the tests)
    void livenessChecked(qint64 seenAt);

    // the connector object on the bus and its name (app, stand-in, woken process)
    bool exportConnector();
    // logged in: register with the distributor, set the pusher where needed
    void loggedIn();
    // logged out: unregister, forget
    void loggedOut();
    // the core answered "pusher_set"
    void pusherSet(const QString &endpoint);
    // at login: whether the server still has our pusher (push_check)
    void checkPusher();
    void pusherChecked(const QString &endpoint, bool present);
    int pusherFound() const { return m_pusherFound; }
    // the notification check asks again (pusherFound -1 until answered;
    // 0 at once where no pusher was set)
    Q_INVOKABLE void recheckPusher();
    // A push to ourselves through the gateway and the distributor, the
    // homeserver left out: a made-up event the gateway forwards like a
    // real one; it comes back through message(), recognised by its id and
    // never fetched. testPushDone: "ok", "inactive" (push not working),
    // "gateway" (the gateway refused or did not answer), "rejected" (the
    // gateway says the endpoint is dead), "timeout" (nothing came within
    // kTestPushWaitMs)
    Q_INVOKABLE void testPush();
    // the test push's made-up ids: whether a push is the test's
    static bool isTestPush(const QString &roomId, const QString &eventId, const QString &expected);
    // the gateway's request body for the test (public for the tests)
    static QByteArray testPushBody(const QString &eventId, const QString &endpoint);

    // from the D-Bus connector, to the instance whose token the call carries
    static QVariantMap dispatchMessage(const QVariantMap &args);
    static QVariantMap dispatchNewEndpoint(const QVariantMap &args);
    static QVariantMap dispatchUnregistered(const QVariantMap &args);
    QVariantMap message(const QVariantMap &args);
    QVariantMap newEndpoint(const QVariantMap &args);
    QVariantMap unregistered(const QVariantMap &args);

signals:
    void changed();
    // a push for this room and event (the woken process fetches it)
    void pushed(const QString &roomId, const QString &eventId);
    // a push with counts only: a room read elsewhere, mostly (a paused
    // sync wakes for it, so the read room's notification goes)
    void countsPushed();
    // a core command to send
    void command(const QVariantMap &cmd);
    void testPushDone(const QString &result);

private:
    void load();
    void save();
    void findDistributor();
    void distributorFound(QStringList names);
    void registerApp();
    // `recheck`: the common gateway was taken after probes without an
    // answer; the push server is asked once more, and only its own
    // gateway changes the pusher
    void discoverGateway(bool recheck = false);
    void setPusherIfNeeded();
    void setStatus(const QString &s);
    bool fromDistributor(const QVariantMap &args) const;
    static UnifiedPush *instanceFor(const QVariantMap &args);
    // the data folder's instance (the first made): the pin and the block live in its push.json
    static UnifiedPush *home();
    // the connector's name: whether its holder is a Rustrx (NameProof)
    void checkConnector(int tries);
    // the connector's name taken, or its holder asked (push on only)
    bool takeConnector();
    static void setConnector(int state);
    // logged in, switched on, a distributor: registered, unless the
    // connector's name is not ours
    void registerIfFree();
    // the homeserver stops pushing to an endpoint another app receives
    void dropPusher();
    // the pusher for a dead endpoint removed now, or at the next login
    void removePusher(const QString &endpoint);
    // dropped: the distributor's name watched, its return asks again
    void watchDistributor();
    void emitAllChanged();
    // a new endpoint from the distributor (a new token), the pusher moved
    // to it; false when not now (backoff, once per start, not registered)
    bool renew(const char *why);
    void unregisterToken(const QString &token);
    bool renewPending();

    QString m_path;
    QVariantMap m_state;   // enabled, token, endpoint, oldEndpoint, gateway, gatewayGuess, pusherSet, renewedAt, renewals, staleToken
    QString m_distributor;
    QString m_status;
    bool m_loggedIn = false;
    bool m_silenced = false;
    // push on and the account not silenced: a registration is wanted
    bool wanted() const { return enabled() && !m_silenced; }
    // the homeserver's pusher and the distributor's registration off
    void unregisterAll();
    bool m_lookedUp = false;
    // a login waits for the lookup it started, then registers
    bool m_registerWanted = false;
    // only the newest lookup's answer counts
    int m_lookup = 0;
    // a registration waits for the connector's check
    bool m_waitingForConnector = false;
    // the connector object is on the bus (exportConnector)
    bool m_exported = false;
    QNetworkAccessManager *m_net = nullptr;
    int m_pusherFound = -1;
    // the test push waiting to come back: its event id, and its timer
    QString m_testEventId;
    QTimer *m_testTimer = nullptr;
    // probes without an answer since the last answer
    int m_probeTries = 0;
    // dropped by the distributor: the one new registration this process
    // may still ask for (re-armed by a start or the distributor's return)
    bool m_retryArmed = false;
    // and the one a start may ask for (not a process woken for a push)
    bool m_startTry = true;
    bool m_refused = false;
    QDBusServiceWatcher *m_watcher = nullptr;
    // a dead channel: renewed once per start at most; a missing pusher found
    // before the distributor was looked up waits for the lookup
    bool m_renewTried = false;
    bool m_renewPending = false;
    // the liveness check (notifyingSeen): the last push in this process,
    // the login, misses in a row, the last counted miss, one check at a time
    qint64 m_lastPush = 0;
    qint64 m_loggedInAt = 0;
    int m_misses = 0;
    qint64 m_lastMiss = 0;
    bool m_checking = false;
    // the token whose Register waits for its answer
    QString m_registering;
};

// org.unifiedpush.Connector2 at /org/unifiedpush/Connector
class UnifiedPushConnector : public QDBusAbstractAdaptor
{
    Q_OBJECT
    // the connector interface; Q_CLASSINFO takes a literal only
    Q_CLASSINFO("D-Bus Interface", "org.unifiedpush.Connector2")
public:
    explicit UnifiedPushConnector(QObject *object) : QDBusAbstractAdaptor(object) {}
public slots:
    QVariantMap Message(const QVariantMap &args) { return UnifiedPush::dispatchMessage(args); }
    QVariantMap NewEndpoint(const QVariantMap &args) { return UnifiedPush::dispatchNewEndpoint(args); }
    QVariantMap Unregistered(const QVariantMap &args) { return UnifiedPush::dispatchUnregistered(args); }
};

#endif
