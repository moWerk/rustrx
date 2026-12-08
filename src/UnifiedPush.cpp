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
#include "UnifiedPush.h"
#include "Keys.h"
#include "NameProof.h"
#include "Perf.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSharedPointer>
#include <QTimer>
#include <QUrl>
#include <QUuid>

const char *const UnifiedPush::kConnectorName = "org.unifiedpush.Connector.rustrx";


static QVariantMap readState(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QVariantMap();
    return QJsonDocument::fromJson(f.readAll()).object().toVariantMap();
}

static QString statePath(const QString &dataDir)
{
    return dataDir + QLatin1Char('/') + QLatin1String(Keys::kPushStateFile);
}

// every instance, for the connector to find the one a call is for
static QList<UnifiedPush *> s_instances;

// the connector's name in this process (IPC2): not looked at yet, ours,
// its holder being asked, held by another Rustrx (one on its way out), or
// by another app that could not prove it is a Rustrx
enum { ConnectorUnknown, ConnectorOurs, ConnectorChecking, ConnectorRustrx, ConnectorBlocked };
static int s_connector = ConnectorUnknown;
// the distributor waiting for the user's yes (IPC3), once per process
static QString s_offered;
static bool s_offerMade = false;
// a process woken for a push (RUSTRX_PUSH_WAKE)
static bool s_woken = false;

void UnifiedPush::setWoken(bool on)
{
    s_woken = on;
}

QStringList UnifiedPush::accountDirs(const QString &dataDir)
{
    QStringList dirs{ dataDir };
    QDir more(dataDir + QLatin1String("/accounts"));
    for (const QString &name : more.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (name.toInt() > 0 && QFile::exists(more.filePath(name + QLatin1String("/session.json"))))
            dirs << more.filePath(name);
    return dirs;
}

bool UnifiedPush::enabledOnDisk(const QString &dataDir)
{
    return readState(statePath(dataDir)).value("enabled", true).toBool();
}

bool UnifiedPush::blockedOnDisk(const QString &dataDir)
{
    return readState(statePath(dataDir)).value("blocked").toBool();
}

bool UnifiedPush::droppedOnDisk(const QString &dataDir)
{
    if (!enabledOnDisk(dataDir))
        return false;
    for (const QString &dir : accountDirs(dataDir))
        if (readState(statePath(dir)).value("dropped").toBool())
            return true;
    return false;
}

bool UnifiedPush::activeOnDisk(const QString &dataDir)
{
    // another app holds the connector's name: no push reaches Rustrx
    if (blockedOnDisk(dataDir))
        return false;
    for (const QString &dir : accountDirs(dataDir)) {
        const QVariantMap s = readState(statePath(dir));
        if (!s.value("enabled", true).toBool() || !s.value("pusherSet").toBool()
                || s.value("endpoint").toString().isEmpty())
            return false;
    }
    return true;
}

UnifiedPush::UnifiedPush(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_path(statePath(dataDir))
{
    s_instances << this;
    load();
    findDistributor();
}

UnifiedPush::~UnifiedPush()
{
    s_instances.removeAll(this);
}

UnifiedPush *UnifiedPush::home()
{
    return s_instances.isEmpty() ? nullptr : s_instances.first();
}

bool UnifiedPush::blocked() const
{
    return s_connector == ConnectorBlocked;
}

bool UnifiedPush::registered() const
{
    for (const UnifiedPush *p : s_instances)
        if (p->m_state.value("dropped").toBool())
            return false;
    return true;
}

void UnifiedPush::emitAllChanged()
{
    for (UnifiedPush *p : s_instances)
        emit p->changed();
}

QString UnifiedPush::offered() const
{
    return s_offered;
}

QString UnifiedPush::pinned() const
{
    const UnifiedPush *h = home();
    return h ? h->m_state.value("distributor").toString() : QString();
}

UnifiedPush *UnifiedPush::instanceFor(const QVariantMap &args)
{
    for (UnifiedPush *p : s_instances)
        if (p->fromDistributor(args))
            return p;
    return nullptr;
}

QVariantMap UnifiedPush::dispatchMessage(const QVariantMap &args)
{
    if (UnifiedPush *p = instanceFor(args))
        return p->message(args);
    // the distributor wants its id back even when the push is not ours
    QVariantMap answer;
    if (args.contains("id"))
        answer.insert("id", args.value("id"));
    return answer;
}

QVariantMap UnifiedPush::dispatchNewEndpoint(const QVariantMap &args)
{
    UnifiedPush *p = instanceFor(args);
    return p ? p->newEndpoint(args) : QVariantMap();
}

QVariantMap UnifiedPush::dispatchUnregistered(const QVariantMap &args)
{
    UnifiedPush *p = instanceFor(args);
    return p ? p->unregistered(args) : QVariantMap();
}

void UnifiedPush::load()
{
    m_state = readState(m_path);
}

void UnifiedPush::save()
{
    QFile f(m_path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        f.write(QJsonDocument(QJsonObject::fromVariantMap(m_state)).toJson(QJsonDocument::Compact));
    }
    emit changed();
}

void UnifiedPush::setStatus(const QString &s)
{
    if (s == m_status)
        return;
    m_status = s;
    qInfo().noquote() << "push:" << s;
    emit changed();
}

bool UnifiedPush::active() const
{
    return wanted() && !blocked() && m_state.value("pusherSet").toBool() && !m_state.value("endpoint").toString().isEmpty();
}

QString UnifiedPush::gatewayHost() const
{
    return QUrl(m_state.value("gateway").toString()).host();
}

// a distributor running or startable (chooseDistributor), asked without waiting: two blocking bus calls held up the window at
// every start, once per account (0.8.2 audit, ST14). A login waits for
// the answer before it registers.
void UnifiedPush::findDistributor()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    const int lookup = ++m_lookup;
    struct Answers {
        int waiting = 2;
        QStringList names;
    };
    QSharedPointer<Answers> answers(new Answers);
    auto ask = [this, &bus, lookup, answers](const QString &method, int timeoutMs) {
        const QDBusMessage call = QDBusMessage::createMethodCall(QString::fromLatin1(Keys::kDbusService),
                QString::fromLatin1(Keys::kDbusPath), QString::fromLatin1(Keys::kDbusService), method);
        auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(call, timeoutMs), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, lookup, answers](QDBusPendingCallWatcher *w) {
            QDBusPendingReply<QStringList> reply = *w;
            w->deleteLater();
            if (!reply.isError())
                answers->names += reply.value();
            if (--answers->waiting == 0 && lookup == m_lookup)
                distributorFound(answers->names);
        });
    };
    ask(QStringLiteral("ListNames"), -1);
    ask(QStringLiteral("ListActivatableNames"), Keys::kListNamesTimeoutMs);
}

void UnifiedPush::distributorFound(QStringList names)
{
    // the sandbox may hide activatable names: the service files tell too
    const QStringList files = QDir(QString::fromLatin1(Keys::kDbusServicesDir))
            .entryList({ QString::fromLatin1(Keys::kDistributorPrefix) + QStringLiteral("*.service") }, QDir::Files);
    for (const QString &f : files)
        names << f.left(f.size() - 8);
    QString offer;
    const QString was = pinned();
    const QString found = chooseDistributor(names, was, &offer);
    // the first distributor ever is taken without asking, and kept
    UnifiedPush *h = home();
    if (was.isEmpty() && !found.isEmpty() && h) {
        h->m_state.insert("distributor", found);
        h->save();
    }
    if (!offer.isEmpty() && !s_offerMade) {
        s_offerMade = true;
        s_offered = offer;
        qInfo().noquote() << "push: distributor" << was << "is gone and" << offer << "is there: asking first";
        for (UnifiedPush *p : s_instances)
            if (p != this)
                emit p->changed();
    }
    const bool first = !m_lookedUp;
    m_lookedUp = true;
    if (first)
        Perf::mark("distributor");
    if (found != m_distributor) {
        m_distributor = found;
        qInfo().noquote() << "push: distributor" << (found.isEmpty() ? QStringLiteral("none") : found);
        emit changed();
    } else if (first || !offer.isEmpty()) {
        emit changed();
    }
    if (m_state.value("dropped").toBool())
        watchDistributor();
    // a pusher found missing before the lookup: a new endpoint, else the
    // old one set again (registerIfFree)
    if (renewPending()) {
        m_registerWanted = false;
        return;
    }
    if (m_registerWanted) {
        m_registerWanted = false;
        registerIfFree();
    }
}

QString UnifiedPush::chooseDistributor(const QStringList &names, const QString &pinned, QString *offer)
{
    const QString prefix = QString::fromLatin1(Keys::kDistributorPrefix);
    QStringList there;
    for (const QString &n : names)
        if (n.startsWith(prefix) && n.size() > prefix.size() && !there.contains(n))
            there << n;
    there.sort();
    if (offer)
        offer->clear();
    if (!pinned.isEmpty() && there.contains(pinned))
        return pinned;
    const QString foghorn = QString::fromLatin1(Keys::kDistributorFoghorn);
    const QString found = there.contains(foghorn) ? foghorn : there.value(0);
    if (pinned.isEmpty())
        return found;
    if (offer)
        *offer = found;
    return QString();
}

void UnifiedPush::useDistributor(const QString &name)
{
    UnifiedPush *h = home();
    if (name.isEmpty() || name != s_offered || !h)
        return;
    s_offered.clear();
    h->m_state.insert("distributor", name);
    h->save();
    qInfo().noquote() << "push: distributor" << name << "taken with the user's yes";
    for (UnifiedPush *p : s_instances) {
        p->m_distributor = name;
        emit p->changed();
        // the user's yes is worth one more try for a dropped registration
        p->m_retryArmed = true;
        p->registerIfFree();
    }
}

void UnifiedPush::declineDistributor()
{
    if (s_offered.isEmpty())
        return;
    qInfo() << "push: the new distributor not taken, asked again at the next start";
    s_offered.clear();
    for (UnifiedPush *p : s_instances)
        emit p->changed();
}

void UnifiedPush::registerIfFree()
{
    if (!m_loggedIn || !wanted() || m_distributor.isEmpty())
        return;
    if (s_connector == ConnectorChecking) {
        m_waitingForConnector = true;
        return;
    }
    if (s_connector == ConnectorBlocked) {
        dropPusher();
        return;
    }
    // dropped by the distributor (Unregistered): asked again once at once,
    // once per start (a woken process: only for the Unregistered that woke
    // it) and when the distributor comes back on the bus; never in a loop.
    // The stand-in covers meanwhile
    bool ask = true;
    if (m_state.value("dropped").toBool()) {
        ask = m_retryArmed || (m_startTry && !s_woken);
        if (ask) {
            m_retryArmed = false;
            m_startTry = false;
        } else {
            qInfo() << "push: dropped by the distributor, not asking again before the next start";
        }
    }
    // an endpoint that came meanwhile still gets its pusher
    if (ask)
        registerApp();
    setPusherIfNeeded();
}

void UnifiedPush::dropPusher()
{
    const QString endpoint = m_state.value("endpoint").toString();
    if (!m_loggedIn || !m_state.value("pusherSet").toBool() || endpoint.isEmpty())
        return;
    emit command({ { "cmd", "push_remove" }, { "endpoint", endpoint } });
    m_state.remove("pusherSet");
    save();
}

void UnifiedPush::removePusher(const QString &endpoint)
{
    if (endpoint.isEmpty())
        return;
    if (m_loggedIn) {
        emit command({ { "cmd", "push_remove" }, { "endpoint", endpoint } });
        return;
    }
    // a process woken by the Unregistered is not logged in yet: at its login
    QStringList later = m_state.value("dropEndpoints").toStringList();
    if (!later.contains(endpoint))
        later << endpoint;
    m_state.insert("dropEndpoints", later);
}

void UnifiedPush::watchDistributor()
{
    const QString name = m_distributor.isEmpty() ? pinned() : m_distributor;
    if (name.isEmpty())
        return;
    if (!m_watcher) {
        m_watcher = new QDBusServiceWatcher(this);
        m_watcher->setConnection(QDBusConnection::sessionBus());
        m_watcher->setWatchMode(QDBusServiceWatcher::WatchForRegistration);
        connect(m_watcher, &QDBusServiceWatcher::serviceRegistered, this, [this]() {
            if (!m_state.value("dropped").toBool() || !wanted())
                return;
            qInfo() << "push: the distributor is back, asking it again";
            m_retryArmed = true;
            m_registerWanted = m_loggedIn;
            findDistributor();
        });
    }
    m_watcher->setWatchedServices({ name });
}

void UnifiedPush::setConnector(int state)
{
    s_connector = state;
    if (UnifiedPush *h = home()) {
        const bool on = state == ConnectorBlocked;
        if (h->m_state.value("blocked").toBool() != on) {
            if (on)
                h->m_state.insert("blocked", true);
            else
                h->m_state.remove("blocked");
            h->save();
        }
    }
    for (UnifiedPush *p : s_instances) {
        if (state == ConnectorBlocked) {
            p->m_waitingForConnector = false;
            p->dropPusher();
            p->setStatus(QStringLiteral("connector name held by another app"));
        } else if (state != ConnectorChecking && p->m_waitingForConnector) {
            p->m_waitingForConnector = false;
            if (!p->renewPending())
                p->registerIfFree();
        } else if (state != ConnectorChecking && p->m_renewPending && !p->renewPending()) {
            p->setPusherIfNeeded();
        }
        emit p->changed();
    }
}

// The connector's name is held by someone else: a Rustrx on its way out
// (waited for, then the name is taken), or an app that would get the
// pushes, the endpoint and the token (IPC2): then push pauses and the
// stand-in stands in, until a start finds the name free again.
void UnifiedPush::checkConnector(int tries)
{
    s_connector = ConnectorChecking;
    const QString secret = NotifyGate::secret(QFileInfo(m_path).absolutePath() + QLatin1Char('/')
                                              + QLatin1String(NotifyGate::kSecretFile));
    auto *check = new NameProof::Check(QDBusConnection::sessionBus(), QString::fromLatin1(kConnectorName), secret,
                                       Keys::kProofWaitMs, true, this);
    connect(check, &NameProof::Check::done, this, [this, check, tries](NameProof::Holder holder) {
        check->deleteLater();
        if (holder == NameProof::Holder::Free) {
            if (QDBusConnection::sessionBus().registerService(QString::fromLatin1(kConnectorName))) {
                qInfo() << "push: connector name taken once the other Rustrx let go";
                setConnector(ConnectorOurs);
            } else if (tries > 0) {
                // someone may have taken it in between: looked at again
                checkConnector(tries - 1);
            } else {
                // nobody holds it and still it cannot be had: the sandbox
                // does not let Rustrx own it (no UnifiedPush permission
                // without a distributor installed). No squat, nothing blocked;
                // only a name with an owner that cannot prove itself is one
                qInfo() << "push: the connector name is free but cannot be owned here (no distributor's permission?)";
                setConnector(ConnectorUnknown);
            }
            return;
        }
        if (holder == NameProof::Holder::Rustrx) {
            qInfo() << "push: connector name still held by another Rustrx";
            setConnector(ConnectorRustrx);
            return;
        }
        qWarning() << "push: connector name held by another app; push paused, the stand-in stands in";
        setConnector(ConnectorBlocked);
    });
    check->start();
}

bool UnifiedPush::exportConnector()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    auto *object = new QObject(this);
    new UnifiedPushConnector(object);
    if (!bus.registerObject(QString::fromLatin1(Keys::kConnectorPath), object)) {
        qWarning() << "push: connector object not registered";
        return false;
    }
    m_exported = true;
    return takeConnector();
}

bool UnifiedPush::takeConnector()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.registerService(QString::fromLatin1(kConnectorName))) {
        setConnector(ConnectorOurs);
        return true;
    }
    // push off: the name is not looked into (a block left from an earlier
    // look goes); switching push on looks again
    if (!enabled()) {
        qInfo() << "push: connector name not taken, push is off";
        setConnector(ConnectorUnknown);
        return false;
    }
    qInfo() << "push: connector name not taken" << bus.lastError().name() << "- asking its holder";
    checkConnector(1);
    return false;
}

void UnifiedPush::setEnabled(bool on)
{
    if (on == enabled())
        return;
    m_state.insert("enabled", on);
    save();
    // the connector's name, not looked into while push was off
    if (on && this == home() && s_connector != ConnectorOurs && s_connector != ConnectorChecking && m_exported)
        takeConnector();
    if (on) {
        // an account not logged in registers at its login
        if (m_loggedIn)
            loggedIn();
    } else {
        unregisterAll();
        setStatus(QStringLiteral("off"));
    }
}

void UnifiedPush::unregisterAll()
{
    // off: the homeserver stops pushing, the distributor forgets us
    const QString endpoint = m_state.value("endpoint").toString();
    if (!endpoint.isEmpty() && m_loggedIn)
        emit command({ { "cmd", "push_remove" }, { "endpoint", endpoint } });
    if (!m_distributor.isEmpty() && !m_state.value("token").toString().isEmpty()) {
        QDBusMessage call = QDBusMessage::createMethodCall(m_distributor, QString::fromLatin1(Keys::kDistributorPath),
                QString::fromLatin1(Keys::kDistributorInterface), QStringLiteral("Unregister"));
        call << QVariantMap{ { "token", m_state.value("token") } };
        QDBusConnection::sessionBus().asyncCall(call);
    }
    unregisterToken(m_state.take("staleToken").toString());
    m_state.remove("endpoint");
    m_state.remove("pusherSet");
    // nothing waits for a new registration
    const bool wasDropped = m_state.take("dropped").toBool();
    m_state.remove("droppedAnswered");
    m_refused = false;
    save();
    if (wasDropped)
        emitAllChanged();
}

void UnifiedPush::setSilenced(bool on)
{
    if (on == m_silenced)
        return;
    m_silenced = on;
    if (!enabled())
        return;
    if (on) {
        qInfo() << "push: notifications on this phone off for this account, registration taken off";
        unregisterAll();
        setStatus(QStringLiteral("off for this account on this phone"));
    } else if (m_loggedIn) {
        qInfo() << "push: notifications on this phone on again, registering";
        loggedIn();
    }
    emit changed();
}

void UnifiedPush::loggedIn()
{
    m_loggedIn = true;
    m_loggedInAt = QDateTime::currentMSecsSinceEpoch();
    // pushers for endpoints the distributor dropped before this login
    const QStringList dead = m_state.value("dropEndpoints").toStringList();
    if (!dead.isEmpty()) {
        m_state.remove("dropEndpoints");
        save();
        for (const QString &e : dead)
            removePusher(e);
    }
    // the common gateway taken without an answer from the push server
    if (wanted() && m_state.value("gatewayGuess").toBool() && m_state.value("pusherSet").toBool())
        discoverGateway(true);
    // looked up again (one installed since the start counts); registered
    // with the answer
    m_registerWanted = true;
    findDistributor();
}

void UnifiedPush::loggedOut()
{
    m_loggedIn = false;
    // the homeserver drops the pusher with the session; the distributor too
    if (!m_distributor.isEmpty() && !m_state.value("token").toString().isEmpty()) {
        QDBusMessage call = QDBusMessage::createMethodCall(m_distributor, QString::fromLatin1(Keys::kDistributorPath),
                QString::fromLatin1(Keys::kDistributorInterface), QStringLiteral("Unregister"));
        call << QVariantMap{ { "token", m_state.value("token") } };
        QDBusConnection::sessionBus().asyncCall(call);
    }
    unregisterToken(m_state.value("staleToken").toString());
    // the distributor chosen (IPC3) and the connector's state outlive the login
    const bool on = enabled();
    const QVariant pin = m_state.value("distributor");
    const bool wasBlocked = m_state.value("blocked").toBool();
    // nothing waits for a new registration without a login
    const bool wasDropped = m_state.value("dropped").toBool();
    m_refused = false;
    m_state.clear();
    m_state.insert("enabled", on);
    if (!pin.toString().isEmpty())
        m_state.insert("distributor", pin);
    if (wasBlocked)
        m_state.insert("blocked", true);
    save();
    if (wasDropped)
        emitAllChanged();
}

// at every start (as the spec has it); the endpoint comes by NewEndpoint
void UnifiedPush::registerApp()
{
    if (m_state.value("token").toString().isEmpty()) {
        m_state.insert("token", QUuid::createUuid().toString().mid(1, 36));
        save();
    }
    // the same registration asked for while its answer is out: Foghorn
    // answers the first once the push server gave the endpoint, the second
    // ran into the timeout (the jp26, 2026-12-05)
    const QString token = m_state.value("token").toString();
    if (token == m_registering)
        return;
    m_registering = token;
    QDBusMessage call = QDBusMessage::createMethodCall(m_distributor, QString::fromLatin1(Keys::kDistributorPath),
            QString::fromLatin1(Keys::kDistributorInterface), QStringLiteral("Register"));
    call << QVariantMap{ { "service", QString::fromLatin1(kConnectorName) },
                         { "token", token },
                         { "description", QStringLiteral("Rustrx") } };
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call, Keys::kRegisterTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, token](QDBusPendingCallWatcher *w) {
        QDBusPendingReply<QVariantMap> reply = *w;
        w->deleteLater();
        if (m_registering == token)
            m_registering.clear();
        const bool dropped = m_state.value("dropped").toBool();
        const QVariantMap r = reply.isError() ? QVariantMap() : reply.value();
        if (!reply.isError() && r.value("success").toString() == QLatin1String("REGISTRATION_SUCCEEDED")) {
            setStatus(m_state.value("endpoint").toString().isEmpty() ? QStringLiteral("registered, waiting for an endpoint")
                                                                     : QStringLiteral("registered"));
            return;
        }
        setStatus(QStringLiteral("register failed: ") + (reply.isError() ? reply.error().message() : r.value("reason").toString()));
        // a dropped registration refused again: the stand-in stays
        if (dropped && !m_refused) {
            m_refused = true;
            emit changed();
        }
    });
}

void UnifiedPush::unregisterToken(const QString &token)
{
    if (m_distributor.isEmpty() || token.isEmpty())
        return;
    QDBusMessage call = QDBusMessage::createMethodCall(m_distributor, QString::fromLatin1(Keys::kDistributorPath),
            QString::fromLatin1(Keys::kDistributorInterface), QStringLiteral("Unregister"));
    call << QVariantMap{ { "token", token } };
    QDBusConnection::sessionBus().asyncCall(call);
}

void UnifiedPush::setPusherIfNeeded()
{
    const QString endpoint = m_state.value("endpoint").toString();
    const QString gateway = m_state.value("gateway").toString();
    // a dead endpoint waits for its replacement (renewPending), not set again
    if (!m_loggedIn || !wanted() || blocked() || endpoint.isEmpty() || m_state.value("pusherSet").toBool() || m_renewPending)
        return;
    if (gateway.isEmpty()) {
        discoverGateway();
        return;
    }
    emit command({ { "cmd", "push_set" }, { "endpoint", endpoint }, { "gateway", gateway },
                   { "old", m_state.value("oldEndpoint") }, { "lang", QLocale().name().left(2) } });
}

// at login: a pusher we set may be gone from the server (a password
// change, an admin, an expiry); "active" would claim pushes that never come
void UnifiedPush::checkPusher()
{
    if (m_loggedIn && wanted() && m_state.value("pusherSet").toBool())
        emit command({ { "cmd", "push_check" }, { "endpoint", m_state.value("endpoint") } });
}

// A pusher the homeserver dropped: mostly the gateway refused its
// endpoint (the push server's channel is gone), so setting the same one
// again only repeats that. A new registration with a new token gets a new
// endpoint (the UnifiedPush spec); within the backoff the old one is set
// again, as before
void UnifiedPush::pusherChecked(const QString &endpoint, bool present)
{
    if (endpoint != m_state.value("endpoint").toString())
        return;
    if (m_pusherFound != (present ? 1 : 0)) {
        m_pusherFound = present ? 1 : 0;
        emit changed();
    }
    if (present)
        return;
    m_state.remove("pusherSet");
    save();
    m_renewPending = true;
    if (renewPending())
        return;
    if (m_renewPending)
        qWarning() << "push: the homeserver had dropped the pusher, a new endpoint once the distributor is looked up";
    else
        setPusherIfNeeded();
}

// a pusher found missing, once the distributor is looked up and the
// connector's name is no longer being asked about (a start right after
// another Rustrx left: the jp26, 2026-12-05): a new endpoint, else (false)
// the same one again by the caller (setPusherIfNeeded, registerIfFree)
bool UnifiedPush::renewPending()
{
    if (!m_renewPending || !m_lookedUp || s_connector == ConnectorChecking)
        return false;
    m_renewPending = false;
    if (renew("the homeserver had dropped the pusher"))
        return true;
    qWarning() << "push: the homeserver had dropped the pusher, setting it again";
    return false;
}

bool UnifiedPush::renewDue(qint64 now, qint64 renewedAt, int renewals)
{
    if (renewedAt <= 0)
        return true;
    qint64 wait = Keys::kPushRenewWaitMs;
    for (int i = 0; i < renewals && wait < Keys::kPushRenewMaxWaitMs; ++i)
        wait *= 4;
    return now - renewedAt >= qMin(wait, Keys::kPushRenewMaxWaitMs);
}

bool UnifiedPush::livenessDue(qint64 now, qint64 loggedInAt, qint64 lastMiss, bool checking)
{
    return !checking && now - loggedInAt >= Keys::kPushSettleMs && (lastMiss <= 0 || now - lastMiss >= Keys::kPushMissGapMs);
}

bool UnifiedPush::pushedFor(qint64 seenAt, qint64 lastPush)
{
    return lastPush > 0 && lastPush >= seenAt - Keys::kPushSlackMs;
}

bool UnifiedPush::renew(const char *why)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // a dropped registration has its own way back (unregistered); a woken
    // process never registers at its start; another app's name: no push
    if (m_renewTried || s_woken || !m_loggedIn || !wanted() || m_distributor.isEmpty()
            || s_connector == ConnectorBlocked || s_connector == ConnectorChecking
            || m_state.value("dropped").toBool() || m_state.value("token").toString().isEmpty())
        return false;
    if (!renewDue(now, m_state.value("renewedAt").toLongLong(), m_state.value("renewals").toInt())) {
        qInfo() << "push:" << why << "- no new endpoint yet, one was asked for lately";
        return false;
    }
    m_renewTried = true;
    qWarning() << "push:" << why << "- asking the distributor for a new endpoint";
    // the old registration goes once the new endpoint is in (newEndpoint):
    // a Register for the old token still on its way (every start asks)
    // would otherwise bring it back after the Unregister (the jp26,
    // 2026-12-05); its Unregistered carries the old token, ours no more
    // (fromDistributor), so it is no drop
    const QString stale = m_state.value("staleToken").toString();
    if (!stale.isEmpty())
        unregisterToken(stale);
    m_state.insert("staleToken", m_state.value("token"));
    // the old pusher, if the server still has it, goes with the new one's
    // push_set; one older still waiting for that goes now
    const QString endpoint = m_state.value("endpoint").toString();
    const QString older = m_state.value("oldEndpoint").toString();
    if (!endpoint.isEmpty()) {
        if (!older.isEmpty() && older != endpoint)
            removePusher(older);
        m_state.insert("oldEndpoint", endpoint);
    }
    m_state.remove("endpoint");
    m_state.remove("pusherSet");
    m_state.remove("token");
    m_state.insert("renewedAt", now);
    m_state.insert("renewals", m_state.value("renewals").toInt() + 1);
    m_misses = 0;
    save();
    // Settings shows the register answer's status, as at any registration
    registerApp();
    return true;
}

// With push active, a message the server counts as notifying (its own
// count rose, RoomLists::pushExpected) comes with a push (the homeserver
// pushes it whether Rustrx runs or not, and the distributor
// hands it to whoever holds the connector's name: this process). A row of
// them without any push is a channel that went dead behind a pusher the
// homeserver still has (pusher checked: present), which only a new
// endpoint mends
void UnifiedPush::notifyingSeen()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (s_woken || !m_loggedIn || !active() || s_connector != ConnectorOurs || m_renewTried
            || !livenessDue(now, m_loggedInAt, m_lastMiss, m_checking))
        return;
    m_checking = true;
    QTimer::singleShot(Keys::kPushWaitMs, this, [this, now]() { livenessChecked(now); });
}

void UnifiedPush::livenessChecked(qint64 seenAt)
{
    m_checking = false;
    if (!active())
        return;
    if (pushedFor(seenAt, m_lastPush)) {
        m_misses = 0;
        return;
    }
    m_lastMiss = QDateTime::currentMSecsSinceEpoch();
    ++m_misses;
    qInfo() << "push: a notifying message came without a push," << m_misses << "in a row";
    if (m_misses >= Keys::kPushMisses)
        renew("no push for the last notifying messages");
}

void UnifiedPush::pusherSet(const QString &endpoint)
{
    if (endpoint != m_state.value("endpoint").toString())
        return;
    m_state.insert("pusherSet", true);
    m_state.remove("oldEndpoint");
    // a dropped registration replaced: push works again, no stand-in needed
    const bool wasDropped = m_state.take("dropped").toBool();
    m_state.remove("droppedAnswered");
    save();
    if (wasDropped)
        emitAllChanged();
    setStatus(QStringLiteral("active"));
}

QString UnifiedPush::gatewayFor(bool answered, const QByteArray &body, const QString &probe)
{
    if (!answered)
        return QString();
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    const bool own = o.value("unifiedpush").toObject().value("gateway").toString() == QLatin1String("matrix");
    return own ? probe : QString::fromLatin1(Keys::kCommonGateway);
}

// the push server's own Matrix gateway where it has one (ntfy does), else
// the UnifiedPush project's common gateway, which then sees room and event
// ids. No answer at all is asked again a few times first; the common one
// taken after that is a guess, asked about again at the next login.
void UnifiedPush::discoverGateway(bool recheck)
{
    const QUrl endpoint(m_state.value("endpoint").toString());
    QUrl probe;
    probe.setScheme(endpoint.scheme());
    probe.setHost(endpoint.host());
    probe.setPort(endpoint.port());
    probe.setPath(QString::fromLatin1(Keys::kPushNotifyPath));
    if (!m_net)
        m_net = new QNetworkAccessManager(this);
    QNetworkReply *reply = m_net->get(QNetworkRequest(probe));
    const QString host = endpoint.host();
    connect(reply, &QNetworkReply::finished, this, [this, reply, probe, recheck, host]() {
        reply->deleteLater();
        // the endpoint moved to another push server meanwhile
        if (QUrl(m_state.value("endpoint").toString()).host() != host)
            return;
        const bool answered = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid();
        QString gateway = gatewayFor(answered, reply->readAll(), probe.toString());
        if (recheck) {
            // only the push server's own gateway is worth a new pusher
            if (gateway != probe.toString() || !m_state.value("gatewayGuess").toBool())
                return;
            qInfo().noquote() << "push: gateway" << probe.host() << "(the push server's), was a guess";
            // the pusher is set anew over the old one (same pushkey);
            // pusherSet stays, so push counts as active throughout
            m_state.insert("gateway", gateway);
            m_state.remove("gatewayGuess");
            save();
            emit command({ { "cmd", "push_set" }, { "endpoint", m_state.value("endpoint") }, { "gateway", gateway },
                           { "lang", QLocale().name().left(2) } });
            return;
        }
        if (gateway.isEmpty() && m_probeTries < Keys::kGatewayProbeRetries) {
            const int wait = Keys::kGatewayProbeRetryMs << (2 * m_probeTries++);
            qInfo().noquote() << "push: gateway probe without an answer, again in" << wait / 1000 << "s";
            QTimer::singleShot(wait, this, [this]() { setPusherIfNeeded(); });
            return;
        }
        m_probeTries = 0;
        const bool guess = gateway.isEmpty();
        if (guess)
            gateway = QString::fromLatin1(Keys::kCommonGateway);
        qInfo().noquote() << "push: gateway" << QUrl(gateway).host()
                          << (gateway == probe.toString() ? "(the push server's)" : guess ? "(common, a guess)" : "(common)");
        m_state.insert("gateway", gateway);
        if (guess)
            m_state.insert("gatewayGuess", true);
        else
            m_state.remove("gatewayGuess");
        save();
        setPusherIfNeeded();
    });
}

// A call on the connector is the distributor's only when it carries the
// token we registered with. With none stored (logged out, or before the
// first registration) no call is: "" == "" would let any bus client set
// the endpoint.
bool UnifiedPush::fromDistributor(const QVariantMap &args) const
{
    const QString token = m_state.value("token").toString();
    return !token.isEmpty() && args.value("token").toString() == token;
}

QVariantMap UnifiedPush::newEndpoint(const QVariantMap &args)
{
    if (!fromDistributor(args))
        return QVariantMap();
    const QString endpoint = args.value("endpoint").toString();
    if (!endpoint.startsWith(QLatin1String("https://"))) {
        setStatus(QStringLiteral("endpoint not https, ignored"));
        return QVariantMap();
    }
    // a new registration after the distributor dropped the last one: the
    // stand-in covers on until its pusher is set (pusherSet)
    if (m_state.value("dropped").toBool()) {
        m_refused = false;
        if (m_watcher)
            m_watcher->setWatchedServices({});
        // an Unregistered from here on is a new drop, not a refusal
        m_state.insert("droppedAnswered", true);
        save();
        qInfo() << "push: registered again after the distributor dropped it";
        emit changed();
    }
    // a renewal's new endpoint: now the old registration goes
    const QString stale = m_state.take("staleToken").toString();
    if (!stale.isEmpty()) {
        unregisterToken(stale);
        save();
    }
    if (endpoint != m_state.value("endpoint").toString()) {
        const QString old = m_state.value("endpoint").toString();
        if (!old.isEmpty() && m_state.value("pusherSet").toBool())
            m_state.insert("oldEndpoint", old);
        m_state.insert("endpoint", endpoint);
        m_state.remove("pusherSet");
        // a new push server may have its own gateway (after a renewal the
        // endpoint it replaces is the old one)
        const QString was = old.isEmpty() ? m_state.value("oldEndpoint").toString() : old;
        if (QUrl(was).host() != QUrl(endpoint).host()) {
            m_state.remove("gateway");
            m_state.remove("gatewayGuess");
        }
        save();
        qInfo() << "push: new endpoint," << endpoint.size() << "bytes";
    }
    setPusherIfNeeded();
    return QVariantMap();
}

// The distributor dropped the registration (the user switched its push
// server, removed its account, or confirms our own Unregister). Push off:
// that confirmation, forgotten. Push on: the homeserver's pusher for the
// dead endpoint goes, the stand-in covers (droppedOnDisk, `registered`) and
// the distributor is asked again: once at once, then once per start and
// when it comes back on the bus. Refused again: the stand-in stays.
QVariantMap UnifiedPush::unregistered(const QVariantMap &args)
{
    if (!fromDistributor(args))
        return QVariantMap();
    const QString endpoint = m_state.value("endpoint").toString();
    const QString old = m_state.value("oldEndpoint").toString();
    m_state.remove("endpoint");
    m_state.remove("oldEndpoint");
    m_state.remove("pusherSet");
    // a new registration takes a new token (the old one is the distributor's no more)
    m_state.remove("token");
    if (!enabled()) {
        save();
        setStatus(QStringLiteral("unregistered by the distributor"));
        return QVariantMap();
    }
    removePusher(endpoint);
    if (old != endpoint)
        removePusher(old);
    const bool again = m_state.value("dropped").toBool() && !m_state.value("droppedAnswered").toBool();
    m_state.insert("dropped", true);
    m_state.remove("droppedAnswered");
    save();
    if (again) {
        // the one new registration refused: no more until the next start
        m_retryArmed = false;
        m_startTry = false;
        m_refused = true;
        setStatus(QStringLiteral("unregistered by the distributor again, the stand-in meanwhile"));
    } else {
        m_retryArmed = true;
        m_refused = false;
        setStatus(QStringLiteral("unregistered by the distributor, registering again"));
    }
    watchDistributor();
    emitAllChanged();
    // after this call is answered: the distributor waits for it
    QTimer::singleShot(0, this, [this]() { registerIfFree(); });
    return QVariantMap();
}

void UnifiedPush::recheckPusher()
{
    m_pusherFound = m_loggedIn && wanted() && m_state.value("pusherSet").toBool() ? -1 : 0;
    emit changed();
    checkPusher();
}

static const char kTestRoom[] = "!rustrx-push-test:localhost";

bool UnifiedPush::isTestPush(const QString &roomId, const QString &eventId, const QString &expected)
{
    return !expected.isEmpty() && roomId == QLatin1String(kTestRoom) && eventId == expected;
}

QByteArray UnifiedPush::testPushBody(const QString &eventId, const QString &endpoint)
{
    // as a homeserver sends it with format event_id_only (docs/PUSH.md)
    const QJsonObject device{ { "app_id", QLatin1String(Keys::kInterface) }, { "pushkey", endpoint },
                              { "data", QJsonObject{ { "format", QStringLiteral("event_id_only") } } } };
    const QJsonObject n{ { "event_id", eventId }, { "room_id", QLatin1String(kTestRoom) },
                         { "counts", QJsonObject{ { "unread", 0 } } }, { "prio", QStringLiteral("high") },
                         { "devices", QJsonArray{ device } } };
    return QJsonDocument(QJsonObject{ { "notification", n } }).toJson(QJsonDocument::Compact);
}

void UnifiedPush::testPush()
{
    const QString endpoint = m_state.value("endpoint").toString();
    const QString gateway = m_state.value("gateway").toString();
    if (!active() || endpoint.isEmpty() || !gateway.startsWith(QLatin1String("https://"))) {
        emit testPushDone(QStringLiteral("inactive"));
        return;
    }
    m_testEventId = QStringLiteral("$rustrx-push-test-") + QUuid::createUuid().toString().mid(1, 8);
    if (!m_net)
        m_net = new QNetworkAccessManager(this);
    if (!m_testTimer) {
        m_testTimer = new QTimer(this);
        m_testTimer->setSingleShot(true);
        connect(m_testTimer, &QTimer::timeout, this, [this]() {
            if (m_testEventId.isEmpty())
                return;
            m_testEventId.clear();
            qInfo() << "push: test push did not come back";
            emit testPushDone(QStringLiteral("timeout"));
        });
    }
    QNetworkRequest request{ QUrl(gateway) };
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply *reply = m_net->post(request, testPushBody(m_testEventId, endpoint));
    const QString asked = m_testEventId;
    qInfo().noquote() << "push: test push through" << QUrl(gateway).host();
    m_testTimer->start(Keys::kTestPushWaitMs);
    connect(reply, &QNetworkReply::finished, this, [this, reply, asked, endpoint]() {
        reply->deleteLater();
        if (asked != m_testEventId)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonArray rejected = QJsonDocument::fromJson(reply->readAll()).object().value("rejected").toArray();
        QString failed;
        if (status != 200)
            failed = QStringLiteral("gateway");
        else if (rejected.contains(endpoint))
            failed = QStringLiteral("rejected");
        if (failed.isEmpty())
            return;
        qInfo().noquote() << "push: test push refused by the gateway, http" << status;
        m_testEventId.clear();
        m_testTimer->stop();
        emit testPushDone(failed);
    });
}

// a push: the gateway's JSON, {"notification": {"room_id", "event_id", ...}}
QVariantMap UnifiedPush::message(const QVariantMap &args)
{
    QVariantMap answer;
    if (args.contains("id"))
        answer.insert("id", args.value("id"));
    if (!fromDistributor(args))
        return answer;
    // the channel works: the liveness check's row ends, the backoff relaxes
    m_lastPush = QDateTime::currentMSecsSinceEpoch();
    m_misses = 0;
    if (m_state.contains("renewals")) {
        m_state.remove("renewals");
        save();
    }
    const QJsonObject n = QJsonDocument::fromJson(args.value("message").toByteArray()).object().value("notification").toObject();
    const QString roomId = n.value("room_id").toString();
    const QString eventId = n.value("event_id").toString();
    // the notification check's own push: back, and nothing to fetch
    if (isTestPush(roomId, eventId, m_testEventId)) {
        qInfo() << "push: test push came back";
        m_testEventId.clear();
        if (m_testTimer)
            m_testTimer->stop();
        emit testPushDone(QStringLiteral("ok"));
        return answer;
    }
    qInfo() << "push: message" << (eventId.isEmpty() ? "without an event (counts only)" : "for an event");
    if (!roomId.isEmpty() && !eventId.isEmpty())
        emit pushed(roomId, eventId);
    return answer;
}
