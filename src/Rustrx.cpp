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
#include "Rustrx.h"
#include "AccountDirs.h"
#include "ClockFormat.h"
#include "SilentAccounts.h"
#include "InstallCheck.h"
#include "NameProof.h"
#include "DebugLog.h"
#include "CoreEvent.h"
#include "DevHook.h"
#include "GstGuard.h"
#include "Media.h"
#include "Mp4.h"
#include "MemProbe.h"
#include "NewMedia.h"
#include "PushPause.h"
#include "OpenCheck.h"
#include "PrivateSettings.h"
#include "RoomLists.h"
#include "RoomModel.h"
#include "ShareAdaptor.h"
#include "TimelineModel.h"
#include "Twemoji.h"
#include "UnifiedPush.h"
#include "Voip.h"
#include "NativeCall.h"
#include "CallRoute.h"
#include "CallState.h"
#include "CameraSizes.h"
#include "OtherPlayers.h"
#include "Keys.h"
#include "Perf.h"
#include "PreviewKinds.h"
#include "RoundAvatar.h"
#include "SecretStore.h"
#include "StoreKeyGuard.h"
#include "Wipe.h"
#include "rustrx_core.h"
#include <sailfishapp.h>

#include <QCamera>
#include <QDBusConnection>
#include <QDBusError>
#include <QDateTime>
#include <QLocale>
#include <QTimeZone>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QClipboard>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QMediaRecorder>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTimer>
#include <QWindow>
#include <qpa/qplatformnativeinterface.h>

#include <limits>

// The core's tokio threads call eventCallback until the process ends; the
// lock and the pointer keep them away from a Rustrx that is being destroyed.
static QMutex s_lock;
static Rustrx *s_instance = nullptr;

QString Rustrx::localPath(const QString &path)
{
    return Media::localPath(path);
}

QString Rustrx::busName() { return QString::fromLatin1(Keys::kBusName); }
QString Rustrx::objectPath() { return QString::fromLatin1(Keys::kObjectPath); }
QString Rustrx::interfaceName() { return QString::fromLatin1(Keys::kInterface); }
QString Rustrx::connectorName() { return QString::fromLatin1(UnifiedPush::kConnectorName); }

// The store's key from the sailfish-secrets plugin, loaded only where it
// can be (its library is not a dependency of the package), handed to the
// core. The key goes from the plugin's buffer straight to the core, which
// keeps its own copy; this one is wiped (Wipe.h, audit B13). False when
// there is none (no plugin, Secrets locked, its prompt not answered).
// `flags`: SecretStore::Flags (Start over, a fresh name after a refusal).
// What came of it besides the key is kept (m_keyState): a refusal shows
// on the Account tab (SEC2), a lost key asks the user first (SEC3).
bool Rustrx::handStoreKeyOn(int flags)
{
    QElapsedTimer secretsTime;
    secretsTime.start();
    char key[128];
    bool haveKey = false;
    int state = SecretStore::NoKey;
    QLibrary secrets(SailfishApp::pathTo(QString::fromLatin1(Keys::kSecretsPlugin)).toLocalFile());
    typedef int (*StoreKeyFn)(char *, int, int, int *);
    if (StoreKeyFn fn = reinterpret_cast<StoreKeyFn>(secrets.resolve(Keys::kSecretsSymbol))) {
        const int n = fn(key, sizeof key, flags, &state);
        haveKey = n > 0 && n < int(sizeof key);
    } else {
        qInfo().noquote() << "startup: no sailfish-secrets plugin:" << secrets.errorString();
    }
    qInfo().noquote() << "startup: store key" << (haveKey ? "from sailfish-secrets" : "none")
                      << "state" << state << "after" << secretsTime.elapsed() << "ms";
    if (haveKey) {
        key[sizeof key - 1] = 0;
        rustrx_set_store_key(key);
        m_haveKey = true;
    }
    Wipe::bytes(key, sizeof key);
    const int keyState = haveKey ? int(SecretStore::KeyOk) : state;
    if (keyState != m_keyState) {
        m_keyState = keyState;
        emit keyStateChanged();
    }
    // only the app asks; the stand-in and a push wake wait for it
    const bool lost = m_keyState == SecretStore::Lost && !m_handover.standIn() && !m_handover.pushWake();
    if (lost != m_storeKeyLost) {
        m_storeKeyLost = lost;
        emit storeKeyLostChanged();
    }
    return haveKey;
}

bool Rustrx::keyAskedByItself() const
{
    return StoreKeyGuard::asksAgainByItself(m_keyState);
}

bool Rustrx::securityPromptMissing() const
{
    return m_keyState == SecretStore::NoPrompt;
}

void Rustrx::keyBeforeLogin()
{
    if (m_haveKey || m_keyState != SecretStore::Refused)
        return;
    qInfo() << "secrets: refused before; a fresh place in Secrets for this login";
    handStoreKeyOn(SecretStore::Redraw);
}

void Rustrx::startOverStore()
{
    if (!m_storeKeyLost)
        return;
    qWarning() << "secrets: the user chose to start over with a new store key";
    m_storeKeyLost = false;
    emit storeKeyLostChanged();
    // whatever the shown account's state: a kept store of an ended session
    // has no session to restore, and its login needs the key as well
    if (m_cur->restoreFailed && !m_cur->restoring) {
        retryRestoreWith(SecretStore::StartOver);
        return;
    }
    handStoreKeyOn(SecretStore::StartOver);
}

bool Rustrx::callDark() const
{
    return m_callState->blanked();
}

bool Rustrx::screenLocked() const
{
    return m_callState->screenLocked();
}

// lipstick reads a window's CATEGORY once, when its surface is first
// mapped: set between create() and the show (lipstick's compositor.qml:
// "call" and "alarm" go to the alarm layer, which lies over the lock screen
// and takes touch while the device is locked; the phone app's call window,
// Sailfish.Lipstick's SystemDialogWindow, does the same, and lipstick
// checks no privilege for it: tested from the sandbox on the C2, 5.2.0.22)
void Rustrx::showOverLock(QObject *window)
{
    QWindow *w = qobject_cast<QWindow *>(window);
    if (!w)
        return;
    if (!w->handle())
        w->create();
    QPlatformNativeInterface *native = QGuiApplication::platformNativeInterface();
    if (native && w->handle())
        native->setWindowProperty(w->handle(), QStringLiteral("CATEGORY"), QStringLiteral("call"));
    else
        qWarning() << "call: no native window, the call page will not show over the lock screen";
    qInfo() << "call: page over the lock screen";
    w->showFullScreen();
    w->raise();
}

void Rustrx::setCallNear(bool near)
{
    if (!m_handover.standIn() && !m_handover.pushWake())
        m_callState->setNear(near);
}

void Rustrx::holdOtherPlayers(bool on)
{
    if (!m_handover.standIn() && !m_handover.pushWake())
        m_otherPlayers->hold(on);
}

void Rustrx::retryRestore()
{
    retryRestoreWith(0);
}

void Rustrx::retryRestoreWith(int flags)
{
    if (!m_cur->restoreFailed || m_cur->restoring || m_keyAsking)
        return;
    askKeyAgain(flags, false);
}

void Rustrx::askKeyAgain(int flags, bool quiet)
{
    m_keyAsking = true;
    m_keyAsk->stop();
    if (!quiet) {
        for (Account *a : m_accounts)
            if (a->restoreFailed)
                a->restoring = true;
        emit stateChanged();
    }
    // after the page has shown that it is asking: Secrets' prompt comes
    // over it, and this waits for the answer; every account waiting for
    // the key gets it
    QTimer::singleShot(quiet ? 0 : Keys::kRestoreRetryPaintMs, this, [this, flags]() {
        const bool key = handStoreKeyOn(flags);
        m_keyAsking = false;
        for (Account *a : m_accounts) {
            if (!a->restoreFailed)
                continue;
            a->restoring = key;
            if (key)
                commandTo(a->key, { { "cmd", "restore" } });
        }
        emit stateChanged();
        if (key)
            m_keyAskAttempt = 0;
        else
            scheduleKeyAsk();
    });
}

void Rustrx::scheduleKeyAsk()
{
    if (m_handover.standIn() || m_handover.pushWake() || m_haveKey || m_keyAsking
            || !StoreKeyGuard::asksAgainByItself(m_keyState))
        return;
    bool waiting = false;
    for (const Account *a : m_accounts)
        waiting = waiting || a->restoreFailed;
    if (!waiting)
        return;
    m_keyAsk->start(StoreKeyGuard::retryDelayMs(m_keyAskAttempt++));
}

bool Rustrx::askKeyByItself(const char *why)
{
    if (m_handover.standIn() || m_handover.pushWake() || m_haveKey || m_keyAsking
            || !StoreKeyGuard::asksAgainByItself(m_keyState))
        return false;
    bool waiting = false;
    for (const Account *a : m_accounts) {
        if (a->restoring)
            return false;
        waiting = waiting || a->restoreFailed;
    }
    if (!waiting)
        return false;
    // in the background, or behind the lock screen: the prompt would wait
    // unseen and hold the app; the next front or unlock asks, and the
    // timer looks again
    const bool front = qGuiApp && qGuiApp->applicationState() == Qt::ApplicationActive;
    if (!front || m_callState->screenLocked()) {
        qInfo() << "secrets: not asking for the store key now:" << why << "front" << front
                << "locked" << m_callState->screenLocked();
        return false;
    }
    qInfo() << "secrets: asking for the store key again by itself:" << why << "attempt" << m_keyAskAttempt;
    askKeyAgain(0, true);
    return true;
}

QString Rustrx::settingsFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QLatin1String("/harbour-rustrx.conf");
}

Rustrx::Rustrx(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_settings(settingsFile(), QSettings::IniFormat)
    , m_media(new Media(&m_settings, this))
    , m_timeline(new TimelineModel(this))
    , m_thread(new TimelineModel(this))
    , m_galleryPictures(new TimelineModel(this))
    , m_galleryFiles(new TimelineModel(this))
{
    s_instance = this;
    m_dataDir = dataDir;
    m_posted.setPath(dataDir + QLatin1Char('/') + QLatin1String(NotifyGate::kPostedFile));
    m_notesKnown = QFile::exists(dataDir + QLatin1Char('/') + QLatin1String(NotifyGate::kPostedFile));
    QDir().mkpath(dataDir);
    m_posted.create();
    checkDevMode();
    m_trim = new QTimer(this);
    m_trim->setSingleShot(true);
    m_trim->setInterval(Keys::kTrimAfterMs);
    connect(m_trim, &QTimer::timeout, this, []() { MemProbe::trim(); });
    m_pushPause = new QTimer(this);
    m_pushPause->setSingleShot(true);
    m_pushPause->setInterval(Keys::kPushPauseAfterMs);
    connect(m_pushPause, &QTimer::timeout, this, &Rustrx::pushPauseNow);
    // the safety check: a paused sync runs again at the first check after
    // Keys::kPushPauseSafetyMs of wall time (a sleeping phone stops timers,
    // and wall time counts the sleep). The check is a timer too, so it runs
    // only while the phone is awake: with a dead push channel, messages wait
    // for the next wakeup after that (mce's wake windows, a push, the screen)
    m_pushPauseCheck = new QTimer(this);
    m_pushPauseCheck->setInterval(Keys::kPushPauseCheckMs);
    connect(m_pushPauseCheck, &QTimer::timeout, this, [this]() {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        bool paused = false;
        for (Account *a : m_accounts) {
            if (!a->syncPaused)
                continue;
            paused = true;
            if (now - a->pausedAtMs >= Keys::kPushPauseSafetyMs)
                pushPauseResume(a, "safety check");
        }
        if (!paused)
            m_pushPauseCheck->stop();
    });
    // each notification reply from its taking to its answer (ReplyWait)
    connect(this, &Rustrx::replyRequested, this, [this](const QString &roomId, const QString &, int account) {
        m_replies.started(account, roomId, QDateTime::currentMSecsSinceEpoch());
    });
    connect(this, &Rustrx::replySent, this, [this](const QString &roomId, int account) { m_replies.ended(account, roomId); });
    connect(this, &Rustrx::replyFailed, this, [this](const QString &roomId, const QString &, bool, int account) {
        m_replies.ended(account, roomId);
    });
    // a session waiting for the store key asks again by itself (0.9.4)
    m_keyAsk = new QTimer(this);
    m_keyAsk->setSingleShot(true);
    connect(m_keyAsk, &QTimer::timeout, this, [this]() {
        if (!askKeyByItself("timer"))
            scheduleKeyAsk();
    });
    if (qGuiApp)
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState st) {
            pushPauseUpdate();
            if (st != Qt::ApplicationActive) {
                m_trim->start();
                return;
            }
            checkDevMode();
            m_keyAskAttempt = 0;
            askKeyByItself("front");
            for (Account *a : m_accounts)
                askRecentDmPresence(a);
        });
    // a share into another account's room names it (shareTo)
    connect(m_media, &Media::command, this, [this](const QVariantMap &cmd) {
        if (!cmd.contains(QStringLiteral("account"))) {
            command(cmd);
            return;
        }
        QVariantMap c = cmd;
        commandTo(c.take(QStringLiteral("account")).toInt(), c);
    });
    connect(m_media, &Media::errorOccurred, this, &Rustrx::errorOccurred);
    connect(m_media, &Media::emoteReady, this, &Rustrx::emoteReady);
    connect(m_media, &Media::emojiCropChecked, this, &Rustrx::emojiCropChecked);
    connect(m_media, &Media::settingsChanged, this, &Rustrx::settingsChanged);
    connect(m_media, &Media::shrinkingChanged, this, &Rustrx::shrinkingVideosChanged);
    // the first account's push; startAccount wires it and makes the others'
    // (its distributor is asked without waiting: perf: distributor)
    m_push = new UnifiedPush(dataDir, this);
    Perf::mark("unifiedpush");
    // (GStreamer only at the first call: perf: gst)
    m_voip = new Voip(this);
    // a call going on holds the stand-in's leave for push (standInLeaveForPush)
    connect(m_voip, &Voip::changed, this, &Rustrx::standInLeaveForPush);
    Perf::mark("voip");
    // a call's events go to the account it is on
    connect(m_voip, &Voip::command, this, [this](const QVariantMap &cmd) { commandTo(m_voipKey, cmd); });
    m_voip->setRelayOnly(callsRelayOnly());
    m_voip->setFallbackStun(callsFallbackStun());
    // the earpiece during a call (the loudspeaker on the speaker button)
    m_callRoute = new CallRoute(this);
    connect(m_voip, &Voip::audioNeeded, m_callRoute, &CallRoute::setActive);
    connect(m_voip, &Voip::speakerChanged, m_callRoute, &CallRoute::setSpeaker);
    // a USB headset's microphone, as chosen once for it (the call page asks)
    if (PrivateStore *store = PrivateStore::instance()) {
        const QString key = QStringLiteral("callMics");
        auto load = [this, store, key] {
            m_callRoute->setMics(QJsonDocument::fromJson(store->value(key).toString().toUtf8()).object().toVariantMap());
        };
        load();
        connect(store, &PrivateStore::changed, m_callRoute, [load, key](const QString &k) {
            if (k == key)
                load();
        });
        connect(m_callRoute, &CallRoute::micChosen, store, [store, key](const QString &device, bool headset) {
            QJsonObject mics = QJsonDocument::fromJson(store->value(key).toString().toUtf8()).object();
            mics.insert(device, headset);
            store->setValue(key, QString::fromUtf8(QJsonDocument(mics).toJson(QJsonDocument::Compact)));
        });
    }
    // the far end's player is made for the output the call plays through
    connect(m_callRoute, &CallRoute::lowLatencyChanged, m_voip, &Voip::setLowLatencyOutput);
    // PulseAudio makes the stream a moment after the player starts (to the
    // low-latency output, or on mainline the card's sink)
    connect(m_voip, &Voip::farAudioStarted, m_callRoute, [this] {
        for (int ms : Keys::kCallRouteFollowMs)
            QTimer::singleShot(ms, m_callRoute, &CallRoute::follow);
    });
    // the screen goes dark at the ear, as in the phone app; the app's call
    // only (the stand-in and a push-woken process ring through their
    // notification)
    m_callState = new CallState(this);
    // the screen off counts as out of front for the push pause
    connect(m_callState, &CallState::screenLockedChanged, this, &Rustrx::pushPauseUpdate);
    m_otherPlayers = new OtherPlayers(QDBusConnection::sessionBus(), this);
    m_presence = new Presence(this);
    m_timeFormat = new MDConfItem(QString::fromLatin1(ClockFormat::kKey), this);
    connect(m_timeFormat, &MDConfItem::valueChanged, this, &Rustrx::hours24Changed);
    // the CPU stays up from ringing or calling to the end, the window-less ring too
    m_voip->setKeepAlive(m_callState);
    connect(m_voip, &Voip::changed, m_callState, [this]() {
        if (!m_handover.standIn() && !m_handover.pushWake()) {
            m_callState->follow(m_voip->state());
            // held in front during video: never dark at the "ear"
            m_callState->setVideo(m_voip->videoActive());
        }
    });
    connect(m_voip, &Voip::speakerChanged, m_callState, &CallState::setSpeaker);
    // a native call (NativeCall.h) has Voip's face: the same earpiece, the
    // same dark screen at the ear, the same CPU keepalive; its commands go
    // to the account it runs on
    m_rtc = new NativeCall(this);
    connect(m_rtc, &NativeCall::command, this, [this](const QVariantMap &cmd) { commandTo(m_rtcKey, cmd); });
    connect(m_rtc, &NativeCall::changed, this, &Rustrx::standInLeaveForPush);
    // a classic invite during a native call is answered busy
    connect(m_rtc, &NativeCall::changed, m_voip, [this] { m_voip->setOtherCall(m_rtc->state() != QLatin1String("idle")); });
    connect(m_rtc, &NativeCall::audioNeeded, m_callRoute, &CallRoute::setActive);
    connect(m_rtc, &NativeCall::speakerChanged, m_callRoute, &CallRoute::setSpeaker);
    connect(m_rtc, &NativeCall::farAudioStarted, m_callRoute, [this] {
        for (int ms : Keys::kCallRouteFollowMs)
            QTimer::singleShot(ms, m_callRoute, &CallRoute::follow);
    });
    m_rtc->setKeepAlive(m_callState);
    connect(m_rtc, &NativeCall::changed, m_callState, [this]() {
        if (!m_handover.standIn() && !m_handover.pushWake())
            m_callState->follow(m_rtc->state());
    });
    connect(m_rtc, &NativeCall::speakerChanged, m_callState, &CallState::setSpeaker);
    connect(m_callState, &CallState::blankedChanged, this, &Rustrx::callDarkChanged);
    connect(m_callState, &CallState::screenLockedChanged, this, &Rustrx::screenLockedChanged);
    connect(m_callState, &CallState::screenLockedChanged, this, [this]() {
        if (m_callState->screenLocked())
            return;
        m_keyAskAttempt = 0;
        askKeyByItself("unlocked");
    });
    m_callState->watchLock();
    // the stand-in and a push-woken process ring but never run a call:
    // whatever hands over to the app (a tap, Answer, a launcher tap) takes
    // the ringing call along
    connect(m_voip, &Voip::changed, this, [this]() {
        if (m_handover.standIn() || m_handover.pushWake()) {
            m_handover.setPendingVoip(m_voip->ringing());
            m_handover.setPendingAccount(m_voipKey);
        }
    });
    connect(m_thread, &TimelineModel::emoteWanted, this, [this](const QString &mxc) {
        command({ { "cmd", "fetch_emote" }, { "mxc", mxc } });
    });
    connect(m_timeline, &TimelineModel::emoteWanted, this, [this](const QString &mxc) {
        command({ { "cmd", "fetch_emote" }, { "mxc", mxc } });
    });
    // "Link previews" changed: asked again under the new setting (a card
    // the new one does not allow is hidden by the chat at once)
    if (PrivateStore *store = PrivateStore::instance())
        connect(store, &PrivateStore::changed, this, [this, store](const QString &key) {
            if (key == QLatin1String("linkPreviews"))
                forgetPreviews();
            if (key == QLatin1String("restrictedMode"))
                applyRestricted();
            // "Notifications on this phone": push registrations follow
            if (key == QLatin1String("silentAccounts"))
                applySilence();
            // "Save received media" counts from the moment it goes on
            if (key == QLatin1String("autoSave") && store->value(key).toBool())
                store->setValue(QStringLiteral("autoSaveSince"), QDateTime::currentMSecsSinceEpoch());
            if (key == QLatin1String("autoSave") || key == QLatin1String("autoSaveSince")
                    || key == QLatin1String("mediaAutoload"))
                for (Account *a : m_accounts)
                    if (a->loggedIn)
                        pushAutoSave(a);
        });
    m_since.start();
    m_settle = new QTimer(this);
    m_settle->setSingleShot(true);
    m_settle->setInterval(Keys::kPerfSettleMs);
    connect(m_settle, &QTimer::timeout, this, [this]() {
        Perf::mark("settled", Perf::ms() - Keys::kPerfSettleMs, QStringLiteral("rooms=%1").arg(m_settleCount));
        Perf::summary();
        m_settle->deleteLater();
        m_settle = nullptr;
    });
    QDir().mkpath(dataDir);
    // the store's key from sailfish-secrets, if it works here; without it the
    // store stays unencrypted (community ports without sailfish-secrets)
    handStoreKeyOn();
    // restricted mode needs the encrypted store: on a phone without a
    // working Sailfish Secrets it never starts on (the new installs'
    // default would otherwise run it with the store unencrypted)
    if (restrictedMode() && !m_haveKey) {
        qWarning() << "restricted mode: no store key on this phone, switched off";
        if (PrivateStore *store = PrivateStore::instance())
            store->setValue(QStringLiteral("restrictedMode"), false);
        DebugLog::setEnabled(debugLog());
    }
    // restricted mode before any core starts: the first client is built
    // with it (the app, the stand-in and a push wake alike)
    rustrx_set_restricted(restrictedMode() ? 1 : 0);
    m_media->setRestricted(restrictedMode());
    // a warning, so it reaches the system log also when restricted mode
    // keeps the debug log off (its info lines go nowhere then): which mode
    // the app, the stand-in and a push wake run in, nothing else
    qWarning().noquote() << "restricted mode:" << (restrictedMode() ? "on" : "off");
    // whether it can be switched on follows the stores and the logins
    connect(this, &Rustrx::encryptionChanged, this, &Rustrx::restrictedModeChanged);
    connect(this, &Rustrx::keyStateChanged, this, &Rustrx::restrictedModeChanged);
    connect(this, &Rustrx::stateChanged, this, &Rustrx::restrictedModeChanged);
    connect(this, &Rustrx::accountsChanged, this, &Rustrx::restrictedModeChanged);
    m_handleEvent = staticMetaObject.method(staticMetaObject.indexOfMethod(
            QMetaObject::normalizedSignature("handleEvent(QVariantMap)").constData()));
    if (!m_handleEvent.isValid())
        qWarning() << "handleEvent not found: no event will arrive";
    // the first account in the data folder as always, the others in
    // accounts/<n>; a folder without a session is left from a logout or a
    // login given up, and goes
    // the merged view's list: every account's rooms, display only
    m_mergedView = m_settings.value(QLatin1String(Keys::kMergedView), false).toBool();
    m_colourAccounts = m_settings.value(QLatin1String(Keys::kColourAccounts), true).toBool();
    m_merged = new RoomLists(&m_settings, QStringLiteral("merged/"), this);
    m_merged->setDisplayOnly(true);
    connect(m_merged, &RoomLists::settingsChanged, this, [this]() { if (m_mergedView) emit settingsChanged(); });
    connect(m_merged, &RoomLists::roomFilterChanged, this, [this]() { if (m_mergedView) emit roomFilterChanged(); });
    connect(m_merged, &RoomLists::spaceFilterChanged, this, [this]() { if (m_mergedView) emit roomFilterChanged(); });
    connect(m_merged, &RoomLists::tagFilterChanged, this, [this]() { if (m_mergedView) emit roomFilterChanged(); });
    connect(m_merged, &RoomLists::tagNamesChanged, this, [this]() { if (m_mergedView) emit roomFilterChanged(); });
    connect(m_merged, &RoomLists::unreadChanged, this, [this]() { if (m_mergedView) emit unreadChanged(); });
    m_allTargets = new RoomModel(this);
    connect(this, &Rustrx::accountsChanged, this, &Rustrx::updateAccountMarks);
    m_cur = startAccount(0, dataDir);
    QDir more(dataDir + QLatin1String("/accounts"));
    QList<int> keys;
    for (const AccountDirs::Dir &d : AccountDirs::numbered(dataDir)) {
        if (!QFile::exists(d.path + QLatin1String("/session.json"))
                && !QFile::exists(d.path + QLatin1String("/relogin.json"))) {
            qInfo() << "accounts: folder" << d.key << "has no login, removed";
            QDir(d.path).removeRecursively();
            continue;
        }
        keys << d.key;
    }
    for (int key : keys)
        startAccount(key, more.filePath(QString::number(key)));
    m_posted.keepAccounts(QList<int>() << 0 << keys);
    if (Account *last = account(m_settings.value(QLatin1String(Keys::kShownAccount), 0).toInt()))
        m_cur = last;
    m_sessionSaved = QFile::exists(m_cur->dir + QLatin1String("/session.json"));
    qInfo().noquote() << "startup:" << m_accounts.size() << "accounts, cores started after" << m_since.elapsed() << "ms,"
                      << Perf::ms() << "ms since main";
    Perf::mark("cores");

    QDBusConnection bus = QDBusConnection::sessionBus();
    // the share sheet calls /share/<method>, the method named in the desktop
    // file's X-Share-Methods ("room"); /share stays for direct callers
    ShareAdaptor *share = new ShareAdaptor(this);
    m_share = share;
    bus.registerObject(QString::fromLatin1(Keys::kSharePath), share, QDBusConnection::ExportScriptableSlots);
    bus.registerObject(QString::fromLatin1(Keys::kShareRoomPath), share, QDBusConnection::ExportScriptableSlots);
    // the name itself is main()'s, taken before the store is opened
    if (!bus.registerObject(QString::fromLatin1(Keys::kObjectPath), this, QDBusConnection::ExportScriptableSlots))
        qWarning() << "D-Bus object not registered:" << bus.lastError().message();
}

Rustrx::~Rustrx()
{
    QMutexLocker lock(&s_lock);
    rustrx_stop();
    s_instance = nullptr;
}

void Rustrx::receiveShare(const QStringList &files, const QString &text)
{
    m_handover.setPendingShare(files, text);
    if (m_handover.handOver())
        return;
    emit activateRequested();
    emit shareRequested(files, text);
}

void Rustrx::openRoomFromNotification(const QString &roomId)
{
    m_handover.setPendingRoom(roomId);
    if (m_handover.handOver())
        return;
    emit activateRequested();
    emit openRoomRequested(roomId);
}

void Rustrx::openAccountRoom(const QString &account, const QString &roomId)
{
    const int key = account.toInt();
    // a line that outlived its account's logout here (or the account's folder,
    // gone at the next start): Rustrx opens as it is, not on an empty login
    // page (mo's logout test 2026-12-29)
    const Account *a = this->account(key);
    if (!a || a->signedOff) {
        qInfo() << "notification of an account logged out here: opening as it is";
        open();
        return;
    }
    m_handover.setPendingAccount(key);
    // the app shows that account; the stand-in hands it over with the room
    requestShow(key);
    openRoomFromNotification(roomId);
}

QString Rustrx::takePendingRoom()
{
    // the account stays for takePendingKnocks when no room was asked for
    // (route() takes the room first; the requests opened the wrong account)
    const QString room = m_handover.takePendingRoom();
    if (!room.isEmpty())
        requestShow(m_handover.takePendingAccount());
    return room;
}

bool Rustrx::takePendingKnocks()
{
    if (!m_handover.takePendingKnocks())
        return false;
    // a request of another account: that account first (0.8 audit)
    requestShow(m_handover.takePendingAccount());
    return true;
}

QList<QObject *> Rustrx::busObjects() const
{
    return { const_cast<Rustrx *>(this), m_share };
}

bool Rustrx::leaving(const char *what) const
{
    if (m_leaving)
        qInfo() << what << "came while Rustrx was leaving, not done";
    return m_leaving;
}

// IPC1: a process of this user (the short-lived helper that runs a
// notification's action); each
// action then checks that its notification is up
bool Rustrx::fromNotifications(const char *what) const
{
    return NotifyGate::fromUser(*this, what);
}

void Rustrx::open()
{
    if (!m_handover.handOver())
        emit activateRequested();
}

// a notification's buttons from before 0.7 name no account: the first one's
void Rustrx::answerCall(const QString &roomId)
{
    if (fromNotifications("answer"))
        answerIn(0, roomId);
}

void Rustrx::answerAccountCall(const QString &account, const QString &roomId)
{
    if (fromNotifications("answer"))
        answerIn(account.toInt(), roomId);
}

void Rustrx::answerIn(int key, const QString &roomId)
{
    // a ring that ended (expired, answered, declined, the call over) is not
    // answered: an old notification's Answer, or a copy of one, opens the
    // room only (IPC1c), with no call started there
    if (NotifyGate::answerFor(calledFromDBus(), m_posted.rings(key, roomId)) == NotifyGate::Answer::OpenRoom) {
        qInfo() << "call: answer for a ring that is over, the room opened; account" << key;
        openAccountRoom(QString::number(key), roomId);
        return;
    }
    // a ringing call handed over at its ring, the app still starting
    if (markHandedRing(key, roomId, QStringLiteral("answer"))) {
        qInfo() << "call: answered before the app had it, answered when it comes";
        emit callAnswered(roomId);
        return;
    }
    m_handover.setPendingAccount(key);
    requestShow(key);
    // a classic call ringing in that room: answered here, its page follows
    // the call's state
    if (m_voip->state() == QLatin1String("incoming") && m_voip->roomId() == roomId) {
        emit callAnswered(roomId);
        if (m_handover.standIn() || m_handover.pushWake()) {
            QVariantMap invite = m_voip->ringing();
            invite.insert("answer", true);
            m_handover.setPendingVoip(invite);
            m_handover.handOver();
            return;
        }
        m_voip->answer();
        open();
        return;
    }
    m_handover.setPendingCall(roomId);
    emit callAnswered(roomId);
    openRoomFromNotification(roomId);
}

void Rustrx::declineAccountCall(const QString &account, const QString &roomId, const QString &eventId)
{
    if (fromNotifications("decline"))
        declineIn(account.toInt(), roomId, eventId);
}

void Rustrx::startNativeCall(const QString &roomId, const QString &peerName, bool answer)
{
    // one call at a time: a classic one running keeps the line, and so does
    // a native one in another room or on another account (the same one again
    // is the core's to replace)
    if (m_voip->state() != QLatin1String("idle")) {
        qInfo() << "rtc: a classic call runs, native call not started";
        return;
    }
    if (m_rtc->state() != QLatin1String("idle") && (m_rtc->roomId() != roomId || m_rtcKey != m_cur->key)) {
        qInfo() << "rtc: a native call runs elsewhere, native call not started";
        return;
    }
    m_rtcKey = m_cur->key;
    m_rtc->start(roomId, peerName, answer);
}

void Rustrx::directCall(const QString &roomId, const QString &invitee, const QString &name)
{
    if (m_voip->state() != QLatin1String("idle") || m_rtc->state() != QLatin1String("idle"))
        return;
    m_directCall = { { "room_id", roomId }, { "invitee", invitee }, { "name", name }, { "account", m_cur->key } };
    commandTo(m_cur->key, { { "cmd", "rtc_pick" }, { "room_id", roomId } });
}

void Rustrx::declineIn(int key, const QString &roomId, const QString &eventId)
{
    if (leaving("decline"))
        return;
    // only the ring that is up, by its own event (a classic call's is "")
    if (calledFromDBus() && !m_posted.mayDecline(key, roomId, eventId)) {
        qInfo() << "call: decline for a ring that is not up, ignored; account" << key;
        return;
    }
    if (markHandedRing(key, roomId, QStringLiteral("decline"))) {
        qInfo() << "call: declined before the app had it, declined when it comes";
        emit callAnswered(roomId);
        return;
    }
    emit callAnswered(roomId);
    if (m_voip->state() == QLatin1String("incoming") && m_voip->roomId() == roomId && m_voipKey == key) {
        m_voip->reject();
        return;
    }
    if (!eventId.isEmpty())
        commandTo(key, { { "cmd", "call_decline" }, { "room_id", roomId }, { "event_id", eventId } });
}

void Rustrx::markRoomRead(const QString &roomId)
{
    markAccountRoomRead(QStringLiteral("0"), roomId);
}

void Rustrx::replyFromNotification(const QString &roomId, const QString &text)
{
    replyFromAccountNotification(QStringLiteral("0"), roomId, text);
}

void Rustrx::reactFromNotification(const QString &roomId, const QString &eventId, const QString &key)
{
    reactFromAccountNotification(QStringLiteral("0"), roomId, eventId, key);
}

// these three: only for a room line that is up (IPC1 b), its event and
// emoji for a reaction
void Rustrx::markAccountRoomRead(const QString &account, const QString &roomId)
{
    if (leaving("mark as read"))
        return;
    if (!fromNotifications("mark as read"))
        return;
    if (calledFromDBus() && !m_posted.hasRoom(account.toInt(), roomId)) {
        qInfo() << "notification: mark as read for no line of ours, ignored; account" << account;
        return;
    }
    qInfo() << "notification: mark as read, account" << account;
    emit markReadRequested(roomId, account.toInt());
}

// the user typed text: it is sent, or they are told it was not
// (NotifyGate::replyFor); another user's call gets neither
void Rustrx::replyFromAccountNotification(const QString &account, const QString &roomId, const QString &text)
{
    if (!fromNotifications("reply"))
        return;
    const int key = account.toInt();
    if (NotifyGate::replyFor(calledFromDBus(), m_posted.hasRoom(key, roomId), m_leaving) == NotifyGate::Reply::Send) {
        qInfo() << "notification: reply, account" << account;
        emit replyRequested(roomId, text, key);
        return;
    }
    qInfo() << (m_leaving ? "notification: reply came while Rustrx was leaving, not sent; account"
                          : "notification: reply for no line of ours, not sent; account") << account;
    // said in the room's line; the text is not kept as a draft, it may
    // come from any app of the user
    if (this->account(key))
        emit replyFailed(roomId, QString(), false, key);
}

void Rustrx::reactFromAccountNotification(const QString &account, const QString &roomId,
                                          const QString &eventId, const QString &key)
{
    if (leaving("reaction"))
        return;
    if (!fromNotifications("reaction"))
        return;
    if (calledFromDBus() && !m_posted.mayReact(account.toInt(), roomId, eventId, key)) {
        qInfo() << "notification: reaction for no line of ours, ignored; account" << account;
        return;
    }
    qInfo() << "notification: reaction, account" << account;
    emit reactRequested(roomId, eventId, key, account.toInt());
}

void Rustrx::openKnocks()
{
    m_handover.setPendingKnocks(true);
    if (m_handover.handOver())
        return;
    emit activateRequested();
    emit knocksRequested();
}

void Rustrx::openAccountKnocks(const QString &account)
{
    const int key = account.toInt();
    m_handover.setPendingAccount(key);
    requestShow(key);
    openKnocks();
}

void Rustrx::openVerification(const QString &flowId)
{
    // a notification from before 0.9.4 names no account: posted for the
    // account shown then
    openVerificationIn(m_cur->key, flowId);
}

void Rustrx::openAccountVerification(const QString &account, const QString &flowId)
{
    openVerificationIn(account.toInt(), flowId);
}

void Rustrx::openVerificationIn(int key, const QString &flowId)
{
    if (leaving("verification"))
        return;
    if (!fromNotifications("verification"))
        return;
    // the window asks for its page only for a request it has posted
    if (m_handover.standIn() || m_handover.pushWake())
        return;
    qInfo() << "notification: verification request opened, account" << key;
    emit activateRequested();
    // that account first (the window opens the page once it is shown)
    requestShow(key);
    emit verificationRequested(flowId, key);
}

void Rustrx::declineCall(const QString &roomId, const QString &eventId)
{
    if (fromNotifications("decline"))
        declineIn(0, roomId, eventId);
}

void Rustrx::openUrl(const QStringList &urls)
{
    if (urls.isEmpty()) {
        open();
        return;
    }
    const QString uri = urls.first();
    m_handover.setPendingUri(uri);
    if (m_handover.handOver())
        return;
    emit activateRequested();
    emit matrixUriRequested(uri);
}

void Rustrx::quit()
{
    // over D-Bus: the dev flag, or the stand-in's line while it is up,
    // which only the stand-in posts
    if (calledFromDBus() && !QFile::exists(m_dataDir + QLatin1Char('/') + QLatin1String(Keys::kDevCommandsFlag))
            && !NotifyGate::mayQuit(*this, m_handover.standIn(), m_standInLine.up(QDateTime::currentMSecsSinceEpoch())))
        return;
    emit quitRequested();
    leaveWithin(ReplyWait::kHoldMs);
}

void Rustrx::quitForSignal()
{
    emit quitRequested();
    leaveWithin(ReplyWait::kSignalHoldMs);
}

void Rustrx::quitForWindowClosed()
{
    emit quitRequested();
    leaveWithin(ReplyWait::kHoldMs);
}

void Rustrx::leaveWithin(qint64 capMs)
{
    const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + capMs;
    if (m_quitDeadline >= 0) {
        m_quitDeadline = qMin(m_quitDeadline, deadline);
        return;
    }
    m_quitDeadline = deadline;
    leaveStep();
}

void Rustrx::leaveStep()
{
    QList<ReplyWait::Open> late;
    const ReplyWait::Step step = m_replies.step(QDateTime::currentMSecsSinceEpoch(), m_quitDeadline, late);
    // said in each room's line before the process goes
    for (const ReplyWait::Open &o : late)
        replyGaveUp(o.account, o.roomId);
    if (step == ReplyWait::Step::Wait) {
        if (!m_lingerSaid)
            qInfo() << "quit: a notification reply has no answer yet, waiting for it";
        m_lingerSaid = true;
        QTimer::singleShot(Keys::kReplyLingerLookMs, this, &Rustrx::leaveStep);
        return;
    }
    // time for the close (and a "not sent" line) to reach the notification server
    QTimer::singleShot(Keys::kQuitDelayMs, qApp, &QCoreApplication::quit);
}

bool Rustrx::activate()
{
    if (!m_handover.standIn() && !m_handover.pushWake())
        emit activateRequested();
    return false;
}

bool Rustrx::activateWith(const QString &secret)
{
    if (!m_handover.standIn() && !m_handover.pushWake()) {
        emit activateRequested();
        return false;
    }
    // proof of the secret bound to this process's unique name (NameProof::leaveToken)
    const QString own = calledFromDBus() ? connection().baseService() : QString();
    if (own.isEmpty() || !NotifyGate::sameSecret(NameProof::leaveToken(
            NotifyGate::secret(m_dataDir + QLatin1Char('/') + QLatin1String(NotifyGate::kSecretFile)), own), secret)) {
        qWarning().noquote() << "stand-in: asked to leave without the secret, by"
                             << (calledFromDBus() ? message().service() : QStringLiteral("?")) << "; staying";
        return false;
    }
    qInfo() << "stand-in: the app is starting, leaving";
    // what is opened until this process is gone goes to that app
    m_handover.setAppComing();
    // and a call ringing here rings on there; a handover this process asked
    // for is written again, so the app finds it fresh
    if (!m_voip->ringing().isEmpty() || m_handover.asked())
        m_handover.handOver();
    // the app waits for the name: a reply here gets the short wait
    QTimer::singleShot(0, this, [this]() { leaveWithin(ReplyWait::kSignalHoldMs); });
    return true;
}

// A stand-in that covered for push (its registration dropped by the
// distributor, then a new one): not wanted once push works for every
// account, as at its start (main.cpp); never during a call
void Rustrx::standInLeaveForPush()
{
    if (!m_handover.standIn() || m_standInLeaving || m_voip->state() != QLatin1String("idle")
            || m_rtc->state() != QLatin1String("idle")
            || !UnifiedPush::activeOnDisk(m_dataDir))
        return;
    m_standInLeaving = true;
    qInfo() << "stand-in: push works again, leaving";
    // outside any D-Bus call that led here (quit() checks its caller)
    QTimer::singleShot(0, this, &Rustrx::quit);
}

bool Rustrx::background() const
{
    return m_handover.background();
}

void Rustrx::setBackground(bool on)
{
    if (on == background())
        return;
    m_handover.setBackground(on);
    emit settingsChanged();
}

bool Rustrx::downscaleImages() const
{
    return m_media->downscaleImages();
}

void Rustrx::setDownscaleImages(bool on)
{
    m_media->setDownscaleImages(on);
}

int Rustrx::metadataLevel() const
{
    return m_media->metadataLevel();
}

void Rustrx::setMetadataLevel(int level)
{
    m_media->setMetadataLevel(level);
}

int Rustrx::videoTier() const
{
    return m_media->videoTier();
}

void Rustrx::setVideoTier(int tier)
{
    m_media->setVideoTier(tier);
}

QVariantMap Rustrx::shrinkingVideos() const
{
    return m_media->shrinking();
}

bool Rustrx::debugLogKept() const
{
    return m_settings.value(QLatin1String(Keys::kDebugLog), Keys::kDebugLogDefault).toBool();
}

bool Rustrx::debugLog() const
{
    return !restrictedMode() && debugLogKept();
}

void Rustrx::setDebugLog(bool on)
{
    // restricted mode: the switch is not offered, its value kept for after
    if (restrictedMode() || on == debugLogKept())
        return;
    m_settings.setValue(QLatin1String(Keys::kDebugLog), on);
    DebugLog::setEnabled(on);
    emit settingsChanged();
}

bool Rustrx::restrictedMode() const
{
    PrivateStore *store = PrivateStore::instance();
    return (store ? store->value(QStringLiteral("restrictedMode"))
                  : PrivateStore::defaultValue(QStringLiteral("restrictedMode"))).toBool();
}

bool Rustrx::restrictedAvailable() const
{
    if (!m_haveKey)
        return false;
    for (const Account *a : m_accounts)
        if (a->loggedIn && a->storeState != QLatin1String("encrypted"))
            return false;
    return true;
}

void Rustrx::applyRestricted()
{
    const bool on = restrictedMode();
    // the switch is offered only with every store encrypted; set by hand
    // in the file otherwise, it goes back
    if (on && !restrictedAvailable()) {
        qWarning() << "restricted mode: not available without an encrypted store, switched off again";
        if (PrivateStore *store = PrivateStore::instance())
            store->setValue(QStringLiteral("restrictedMode"), false);
        return;
    }
    qWarning().noquote() << "restricted mode:" << (on ? "on" : "off");
    rustrx_set_restricted(on ? 1 : 0);
    m_media->setRestricted(on);
    DebugLog::setEnabled(debugLog());
    // every core: a logged-in one builds its client anew (the key strategy
    // and the decryption are fixed per client)
    for (Account *a : m_accounts)
        commandTo(a->key, { { "cmd", "set_restricted_mode" }, { "on", on } });
    forgetPreviews();
    emit settingsChanged();
    emit restrictedModeChanged();
}

bool Rustrx::callsRelayOnly() const
{
    return m_settings.value(QLatin1String(Keys::kVoipRelayOnly), Keys::kVoipRelayOnlyDefault).toBool();
}

void Rustrx::setCallsRelayOnly(bool on)
{
    if (on == callsRelayOnly())
        return;
    m_settings.setValue(QLatin1String(Keys::kVoipRelayOnly), on);
    m_voip->setRelayOnly(on);
    emit settingsChanged();
}

bool Rustrx::callsFallbackStun() const
{
    return m_settings.value(QLatin1String(Keys::kVoipFallbackStun), Keys::kVoipFallbackStunDefault).toBool();
}

void Rustrx::setCallsFallbackStun(bool on)
{
    if (on == callsFallbackStun())
        return;
    m_settings.setValue(QLatin1String(Keys::kVoipFallbackStun), on);
    m_voip->setFallbackStun(on);
    emit settingsChanged();
}

// The bundle stays in the app's own cache and goes to the share sheet from
// there (audit SEC8: in Downloads every app with that permission read who
// the user talks to). sailfish-share runs outside the sandbox and reads
// it; the mail and MMS plugins hand the receiving app a file descriptor
// (replaceFileResourcesWithFileDescriptors), the Bluetooth and cloud ones
// go through the transfer engine (seen on the C2, 5.2). An earlier
// bundle there, and the copies earlier builds left in Downloads, go first.
qint64 Rustrx::logSince() const
{
    return DebugLog::oldestEntry();
}

QString Rustrx::shareableLog()
{
    QString device;
    QFile release(QStringLiteral("/etc/sailfish-release"));
    if (release.open(QIODevice::ReadOnly)) {
        for (const QByteArray &line : release.readAll().split('\n'))
            if (line.startsWith("VERSION=")) device = QString::fromUtf8(line.mid(8)).remove('"');
    }
    // the first line says what it is (the author, 12-03)
    const QString header = QStringLiteral("Rustrx %1 debug log, anonymised: IDs as numbers (me, user1, room1, ...), addresses left out\n"
                                          "core %2, Sailfish OS %3, written %4")
            .arg(QStringLiteral(APP_VERSION), coreVersion(), device,
                 QDateTime::currentDateTime().toString(Qt::ISODate));
    // one's own accounts become me, me2, ...: the shown one first
    QStringList own;
    if (m_cur)
        own << (m_cur->loggedIn ? m_cur->userId : m_cur->keptUser);
    for (const Account *a : m_accounts)
        own << (a->loggedIn ? a->userId : a->keptUser);
    own.removeAll(QString());
    own.removeDuplicates();
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
            + QLatin1Char('/') + QLatin1String(Keys::kSharedLogDir);
    DebugLog::removeCopies(dir);
    const int old = DebugLog::removeCopies(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    if (old)
        qInfo() << "debug log:" << old << "copies of earlier builds removed from Downloads";
    return DebugLog::collect(dir, header, own);
}

int Rustrx::clearLog()
{
    DebugLog::removeCopies(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                           + QLatin1Char('/') + QLatin1String(Keys::kSharedLogDir));
    const int copies = DebugLog::clear(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    qInfo() << "debug log: cleared," << copies << "shared copies removed";
    return copies;
}

// the room lists' state, kept in each account's RoomLists
// The tabs show the merged list while it is on; what is looked up by a
// room's id (roomInfo, the first unread room, sharing's targets, the
// requests to join) stays with the shown account, which opening a room of
// the merged list switches to first.
RoomLists *Rustrx::shownLists() const
{
    return m_mergedView ? m_merged : m_cur->lists;
}

void Rustrx::refreshMerged(bool full)
{
    if (!m_mergedView)
        return;
    QList<QPair<int, QVariantList>> all;
    // each account's hidden spaces and tags, as its own lists keep them
    QHash<int, RoomLists::Hidden> hidden;
    for (const Account *a : m_accounts)
        if (a->loggedIn) {
            all.append({ a->key, a->lastRooms });
            if (!a->lists->hidden().isEmpty())
                hidden.insert(a->key, a->lists->hidden());
        }
    m_merged->setHiddenOf(hidden);
    QVector<QString> uids;
    const QVariantList rows = RoomLists::mergeAccounts(all, &m_mergeCache, &uids);
    m_merged->setRooms(rows, uids, full);
}

void Rustrx::setMergedView(bool on)
{
    if (on == m_mergedView)
        return;
    // the filter by space names a row of the list being left; the tag
    // filter goes with it, as both filters do
    shownLists()->setSpaceFilter(QString());
    shownLists()->setTagFilter(QString());
    m_mergedView = on;
    m_settings.setValue(QLatin1String(Keys::kMergedView), on);
    qInfo() << "accounts: merged view" << on;
    refreshMerged();
    // the tabs' settings are shared, each list caches them: the one that
    // comes in reads them again
    shownLists()->reloadSettings();
    emit mergedViewChanged();
    emit shownAccountChanged();
    emit unreadChanged();
    emit settingsChanged();
    emit roomFilterChanged();
}

void Rustrx::setColourAccounts(bool on)
{
    if (on == m_colourAccounts)
        return;
    m_colourAccounts = on;
    m_settings.setValue(QLatin1String(Keys::kColourAccounts), on);
    emit mergedViewChanged();
}

int Rustrx::unreadTotal() const { return shownLists()->unreadTotal(); }
int Rustrx::unreadChats() const { return shownLists()->unreadChats(); }
int Rustrx::coverUnread() const { return shownLists()->coverUnread(); }
int Rustrx::coverChats() const { return shownLists()->coverChats(); }
bool Rustrx::coverFloor() const { return shownLists()->coverFloor(); }

QVariantMap Rustrx::wideSizes(QObject *camera, int screenWidth) const
{
    QVariantMap out;
    // the Camera item's QCamera (a property QML does not see)
    QCamera *cam = camera ? qobject_cast<QCamera *>(camera->property("mediaObject").value<QObject *>()) : nullptr;
    if (!cam)
        return out;
    // a recorder of our own on the page's camera only asks what the
    // encoder takes; it records nothing and lets go when it goes
    QMediaRecorder recorder(cam);
    out.insert(QStringLiteral("video"), CameraSizes::largestWide(recorder.supportedResolutions()));
    out.insert(QStringLiteral("viewfinder"), CameraSizes::viewfinderWide(cam->supportedViewfinderResolutions(), screenWidth));
    return out;
}
RoomModel *Rustrx::rooms() const { return shownLists()->rooms(); }
RoomModel *Rustrx::people() const { return shownLists()->people(); }
RoomModel *Rustrx::favourites() const { return shownLists()->favourites(); }
RoomModel *Rustrx::all() const { return shownLists()->all(); }
RoomModel *Rustrx::spaces() const { return shownLists()->spaces(); }
RoomModel *Rustrx::targets() const { return m_cur->lists->targets(); }
QVariantList Rustrx::knockRequests() const { return m_cur->lists->knockRequests(); }
QVariantList Rustrx::allKnockRequests() const
{
    QList<QPair<int, QVariantList>> all;
    for (const Account *a : m_accounts)
        if (a->loggedIn)
            all.append({ a->key, a->lists->knockRequests() });
    return RoomLists::knocksOfAccounts(all);
}
QVariantList Rustrx::inbox() const { return m_cur->lists->inbox(); }
QVariantList Rustrx::allInbox() const
{
    QList<QPair<int, QVariantList>> all;
    for (const Account *a : m_accounts)
        if (a->loggedIn)
            all.append({ a->key, a->lists->inbox() });
    return RoomLists::inboxOfAccounts(all);
}
void Rustrx::dismissInbox(int key, const QString &eventId)
{
    Account *a = key < 0 ? m_cur : account(key);
    if (a)
        a->lists->dismissInbox(eventId);
}
QString Rustrx::currentTab() const { return shownLists()->currentTab(); }
void Rustrx::setCurrentTab(const QString &kind) { shownLists()->setCurrentTab(kind); }
QString Rustrx::sortOrder() const { return shownLists()->sortOrder(); }
void Rustrx::setSortOrder(const QString &order) { shownLists()->setSortOrder(order); }
bool Rustrx::favsOnTop() const { return shownLists()->favsOnTop(); }
void Rustrx::setFavsOnTop(bool on) { shownLists()->setFavsOnTop(on); }
bool Rustrx::lowLast() const { return shownLists()->lowLast(); }
void Rustrx::setLowLast(bool on) { shownLists()->setLowLast(on); }
bool Rustrx::hideMuted() const { return shownLists()->hideMuted(); }
void Rustrx::setHideMuted(bool on) { shownLists()->setHideMuted(on); }
bool Rustrx::unreadOnly() const { return shownLists()->unreadOnly(); }
void Rustrx::setUnreadOnly(bool on) { shownLists()->setUnreadOnly(on); }
bool Rustrx::mentionsOnly() const { return shownLists()->mentionsOnly(); }
void Rustrx::setMentionsOnly(bool on) { shownLists()->setMentionsOnly(on); }
bool Rustrx::invitesOnly() const { return shownLists()->invitesOnly(); }
void Rustrx::setInvitesOnly(bool on) { shownLists()->setInvitesOnly(on); }
bool Rustrx::lowOnly() const { return shownLists()->lowOnly(); }
void Rustrx::setLowOnly(bool on) { shownLists()->setLowOnly(on); }
QString Rustrx::roomFilter() const { return shownLists()->roomFilter(); }
void Rustrx::setRoomFilter(const QString &text) { shownLists()->setRoomFilter(text); }
QString Rustrx::spaceFilter() const { return shownLists()->spaceFilter(); }
void Rustrx::setSpaceFilter(const QString &key) { shownLists()->setSpaceFilter(key); }
QString Rustrx::spaceFilterName() const { return shownLists()->spaceFilterName(); }
QString Rustrx::tagFilter() const { return shownLists()->tagFilter(); }
void Rustrx::setTagFilter(const QString &tag) { shownLists()->setTagFilter(tag); }
QStringList Rustrx::tagNames() const { return shownLists()->tagNames(); }

QVariantMap Rustrx::hiddenLists() const
{
    const RoomLists::Hidden &h = m_cur->lists->hidden();
    const auto list = [](const QSet<QString> &set) {
        QStringList l = set.toList();
        l.sort();
        return l;
    };
    return { { "space_rooms", list(h.spaceRooms) }, { "spaces", list(h.spaces) }, { "tags", list(h.tags) } };
}

void Rustrx::setSpaceRoomsShown(const QString &roomId, bool shown) { m_cur->lists->setSpaceRoomsShown(roomId, shown); }
void Rustrx::setSpaceHidden(const QString &roomId, bool hidden) { m_cur->lists->setSpaceHidden(roomId, hidden); }
void Rustrx::setTagRoomsShown(const QString &tag, bool shown) { m_cur->lists->setTagRoomsShown(tag, shown); }
QVariantMap Rustrx::roomInfo(const QString &roomId) const { return m_cur->lists->roomInfo(roomId); }
QVariantMap Rustrx::firstUnread() const
{
    const QVariantMap r = shownLists()->firstUnread();
    if (r.isEmpty())
        return r;
    // the merged view's rows carry their account; the shown account's do not
    return QVariantMap{ { "room_id", r.value("room_id") },
                        { "account", r.contains(QStringLiteral("account")) ? r.value("account").toInt() : m_cur->key } };
}

QVariantList Rustrx::unreadRooms() const
{
    QVariantList out;
    for (const QVariant &v : shownLists()->unreadRooms()) {
        const QVariantMap r = v.toMap();
        out << QVariantMap{ { "room_id", r.value("room_id") },
                            { "account", r.contains(QStringLiteral("account")) ? r.value("account").toInt() : m_cur->key } };
    }
    return out;
}

int Rustrx::knockCountIn(int key) const
{
    const Account *a = account(key);
    return a ? a->lists->knockRequests().size() : 0;
}

void Rustrx::followAllTargets(bool on)
{
    m_allTargetsFollowers = qMax(0, m_allTargetsFollowers + (on ? 1 : -1));
    if (m_allTargetsFollowers)
        refreshAllTargets();
    else
        m_allTargets->setRooms({});
}

void Rustrx::updateAccountMarks()
{
    QVariantMap marks;
    const QVariantList all = accounts();
    if (all.size() > 1) {
        for (const QVariant &v : all) {
            const QVariantMap a = v.toMap();
            QString user = a.value("user_id").toString();
            if (user.startsWith(QLatin1Char('@')))
                user.remove(0, 1);
            marks.insert(QString::number(a.value("key").toInt()), user.section(QLatin1Char(':'), 0, 0));
        }
    }
    if (marks != m_accountMarks) {
        m_accountMarks = marks;
        emit accountMarksChanged();
    }
}

void Rustrx::refreshAllTargets()
{
    if (!m_allTargetsFollowers)
        return;
    QList<QPair<int, QVariantList>> all;
    for (const Account *a : m_accounts)
        if (a->loggedIn)
            all.append({ a->key, a->lastRooms });
    // as each account's targets: joined rooms and chats, no spaces
    QVariantList targets;
    for (const QVariant &v : RoomLists::mergeAccounts(all, &m_mergeCache)) {
        const QVariantMap r = v.toMap();
        const QString state = r.value("state").toString();
        if (r.value("is_space").toBool() || (!state.isEmpty() && state != QLatin1String("joined")))
            continue;
        targets.append(r);
    }
    m_allTargets->setRooms(targets);
}

void Rustrx::shareTo(int key, const QString &roomId, const QStringList &files, const QString &text)
{
    if (!account(key))
        return;
    for (const QString &f : files)
        m_media->sendFile(roomId, f, files.size() == 1 ? text : QString(), QString(), key);
    if (!text.isEmpty() && files.size() != 1)
        commandTo(key, { { "cmd", "send_text" }, { "room_id", roomId }, { "body", text } });
}

void Rustrx::shareGalleryTo(int key, const QString &roomId, const QStringList &files, const QString &text)
{
    if (!account(key) || files.isEmpty())
        return;
    if (files.size() == 1)
        m_media->sendFile(roomId, files.first(), text, QString(), key);
    else
        m_media->sendGallery(roomId, files, text, QString(), key, false);
}

void Rustrx::perf(const QString &step)
{
    // a room's steps are no start-up steps: a line of their own
    if (step.startsWith(QLatin1String("room_"))) {
        qCDebug(Perf::category).noquote().nospace() << "perf: " << step << " t=" << Perf::ms()
                << " open_ms=" << (m_roomPerf.isValid() ? m_roomPerf.elapsed() : -1);
        return;
    }
    Perf::mark(step.toLatin1().constData());
}

// the line before setItems' own: what the core sent and how long it waited
void Rustrx::perfEvent(const QVariantMap &ev, const char *what) const
{
    if (!Perf::on())
        return;
    // all the timeline's ids, the items only where new or changed
    qCDebug(Perf::category).noquote().nospace() << "perf: " << what << " t=" << Perf::ms()
            << " items=" << ev.value("order").toList().size() << " changed=" << ev.value("items").toMap().size()
            << " full=" << ev.value("full").toBool() << " bytes=" << ev.value("perf_bytes").toInt()
            << " parse_us=" << ev.value("perf_parse_us").toLongLong()
            << " queued_ms=" << Perf::ms() - ev.value("perf_rx").toLongLong();
}

QString Rustrx::coreVersion() const
{
    return QString::fromUtf8(rustrx_version());
}

// tokio thread: parse here, hand the map to the GUI thread. The map is
// made before the lock too, which guards only s_instance and the account
// (audit FFI-7: two big events waited for each other's toVariantMap, each
// holding a core thread). Nothing thrown leaves (FFI-12).
void Rustrx::eventCallback(void *ctx, const char *json)
{
    CoreEvent::guarded([ctx, json]() {
        const bool perf = Perf::on();
        QElapsedTimer parse;
        if (perf)
            parse.start();
        const QByteArray raw = QByteArray::fromRawData(json, int(qstrlen(json))); // valid until we return; fromJson copies
        QVariantMap ev = CoreEvent::parsed(raw);
        if (ev.isEmpty())
            return;
        const qint64 parseUs = perf ? parse.nsecsElapsed() / 1000 : 0;
        QMutexLocker lock(&s_lock);
        Rustrx *self = s_instance;
        if (!self)
            return;
        // whose core it came from: its account (fixed from its start on)
        ev.insert(QStringLiteral("account"), static_cast<const Account *>(ctx)->key);
        const QString type = ev.value(QStringLiteral("ev")).toString();
        if (type == QLatin1String("rooms")) {
            static QAtomicInt seen;
            if (!seen.load() && seen.testAndSetRelaxed(0, 1))
                Perf::mark("rooms_received", -1, QStringLiteral("account=%1").arg(static_cast<const Account *>(ctx)->key));
        }
        // the big events carry their size, parse time and arrival for handleEvent's perf: lines
        if (perf && (type == QLatin1String("rooms") || type == QLatin1String("timeline")
                     || type == QLatin1String("thread_timeline"))) {
            ev.insert(QStringLiteral("perf_bytes"), raw.size());
            ev.insert(QStringLiteral("perf_parse_us"), parseUs);
            ev.insert(QStringLiteral("perf_rx"), Perf::ms());
        }
        self->m_handleEvent.invoke(self, Qt::QueuedConnection, Q_ARG(QVariantMap, ev));
    });
}

QString Rustrx::dev(const QString &json)
{
    const QString flag = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
            + QLatin1Char('/') + QLatin1String(Keys::kDevCommandsFlag);
    if (!QFile::exists(flag))
        return QStringLiteral("{\"error\":\"dev commands are off\"}");
    if (leaving("a dev command"))
        return QStringLiteral("{\"error\":\"leaving\"}");
    QVariantMap req = QJsonDocument::fromJson(json.toUtf8()).object().toVariantMap();
    qInfo().noquote() << "dev" << req.value("cmd", req.value("ui", req.keys().value(0))).toString();
    QJsonObject out;
    out["stand_in"] = m_handover.standIn();
    out["push_wake"] = m_handover.pushWake();
    // the stand-in has no window: no pages, no call page
    if (m_handover.standIn() && (req.contains("ui") || req.contains("voip") || req.contains("rtc") || req.value("cmd").toString().startsWith(QLatin1String("call_")))) {
        out["error"] = QStringLiteral("the stand-in is running, not the app");
        return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
    }
    // only what the test tooling sends (DevHook.h), flag or not; an account
    // is added only with the file's text as the token
    QString token;
    {
        QFile f(flag);
        if (f.open(QIODevice::ReadOnly))
            token = QString::fromUtf8(f.read(256)).trimmed();
    }
    const QString refused = DevHook::refusal(req, token);
    req.remove(QStringLiteral("token"));
    if (!refused.isEmpty()) {
        qWarning().noquote() << "dev: refused," << refused;
        out["error"] = refused;
    } else if (req.contains("cmd")) {
        command(req);
        out["ok"] = true;
    } else if (req.value("quit").toBool()) {
        // tests: a clean exit before an install (a kill while the window is
        // up has crashed lipstick, on both phones)
        QTimer::singleShot(200, qApp, &QCoreApplication::quit);
        out["ok"] = true;
    } else if (req.contains("voip")) {
        // calls driven from a shell: place (room_id, invitee, tone, video),
        // answer (camera), hangup, camera (on), switch, status; "tone" plays
        // a test tone instead of the microphone and measures the far end
        // instead of playing it ("wave" its kind), "pattern" a test picture
        // for the camera; "play_ms" the player's buffer, "queue_ms" its queue
        // and "fast": false the policy's sink, to measure against (each for
        // the next call)
        const QString what = req.value("voip").toString();
        if (req.contains("tone"))
            m_voip->setTestTone(req.value("tone").toBool());
        if (req.contains("pattern"))
            m_voip->setTestVideo(req.value("pattern").toBool());
        if (req.contains("aec"))
            m_voip->setEchoCancelling(req.value("aec").toBool());
        if (req.contains("wave")) {
            const QString wave = req.value("wave").toString();
            if (QStringList{ "sine", "ticks", "pink-noise" }.contains(wave))
                m_voip->setTestWave(wave);
        }
        if (req.contains("play_ms"))
            m_voip->setTestPlayBuffer(qBound(0, req.value("play_ms").toInt(), 1000));
        if (req.contains("queue_ms"))
            m_voip->setTestPlayQueue(qBound(0, req.value("queue_ms").toInt(), 1000));
        if (req.contains("fast"))
            m_callRoute->setLowLatency(req.value("fast").toBool());
        if (req.contains("speaker"))
            m_voip->setSpeaker(req.value("speaker").toBool());
        if (what == QLatin1String("place"))
            placeCall(req.value("room_id").toString(), req.value("invitee").toString(), req.value("invitee").toString(),
                      req.value("video").toBool());
        else if (what == QLatin1String("answer"))
            m_voip->answer(req.value("camera").toBool());
        else if (what == QLatin1String("camera"))
            m_voip->setCamera(req.value("on").toBool());
        else if (what == QLatin1String("switch"))
            m_voip->switchCamera();
        else if (what == QLatin1String("hold"))
            m_voip->setHeld(req.value("on").toBool());
        else if (what == QLatin1String("hangup"))
            m_voip->hangup();
        out["voip"] = QJsonObject::fromVariantMap(m_voip->status());
    } else if (req.contains("rtc")) {
        // a native call driven from a shell (review 13): "direct" as the
        // "Direct Matrix call" entry places it (the pick first), "answer" joins the
        // room's call as Answer on its ring does, "mute" with "on", hangup,
        // status
        const QString what = req.value("rtc").toString();
        const QString roomId = req.value("room_id").toString();
        if (what == QLatin1String("direct")) {
            const QVariantMap info = roomInfo(roomId);
            directCall(roomId, info.value("dm_user").toString(), info.value("name").toString());
        } else if (what == QLatin1String("answer")) {
            startNativeCall(roomId, QString(), true);
        } else if (what == QLatin1String("mute")) {
            m_rtc->setMuted(req.value("on").toBool());
        } else if (what == QLatin1String("hold")) {
            m_rtc->setHeld(req.value("on").toBool());
        } else if (what == QLatin1String("hangup")) {
            m_rtc->hangup();
        }
        out["rtc"] = QJsonObject{ { "state", m_rtc->state() }, { "room_id", m_rtc->roomId() }, { "muted", m_rtc->muted() }, { "held", m_rtc->held() },
                                  { "end_reason", m_rtc->endReason() }, { "reconnecting", m_rtc->reconnecting() } };
    } else if (req.contains("memory")) {
        // measuring on the phones: the process, the heap and the window's
        // textures; "trim" runs malloc_trim(0) between two readings
        auto figures = []() {
            QVariantMap f = MemProbe::processFigures();
            f.insert(QStringLiteral("heap"), MemProbe::heapFigures());
            QVariantList scenes;
            for (QWindow *w : QGuiApplication::topLevelWindows())
                if (QQuickWindow *qw = qobject_cast<QQuickWindow *>(w))
                    scenes.append(MemProbe::sceneFigures(qw->contentItem()));
            f.insert(QStringLiteral("scene"), scenes);
            return QJsonObject::fromVariantMap(f);
        };
        out["memory"] = figures();
        if (req.value("trim").toBool()) {
            QElapsedTimer took;
            took.start();
            out["trim_released"] = MemProbe::trim();
            out["trim_ms"] = took.elapsed();
            out["after"] = figures();
        }
    } else if (req.contains("rooms")) {
        QJsonArray rooms;
        const QHash<QString, QVariantMap> &byId = m_cur->lists->roomsById();
        for (auto it = byId.cbegin(); it != byId.cend(); ++it) {
            QJsonObject r;
            for (const char *key : { "room_id", "name", "is_dm", "encrypted", "unread", "unread_floor", "marked_unread", "notifications", "notifications_floor", "state", "tags" })
                r[key] = QJsonValue::fromVariant(it.value().value(key));
            rooms.append(r);
        }
        out["rooms"] = rooms;
    } else if (req.contains("state")) {
        out["logged_in"] = m_cur->loggedIn;
        out["sync"] = m_cur->syncState;
        out["open_room"] = m_openRoomId;
        out["verification"] = m_cur->verificationState;
        out["recovery"] = m_cur->recoveryState;
        out["new_login"] = m_cur->newLogin;
        out["account"] = m_cur->key;
        out["accounts"] = QJsonArray::fromVariantList(accounts());
        out["active"] = qGuiApp && qGuiApp->applicationState() == Qt::ApplicationActive;
    } else if (req.contains("ui")) {
        emit devUi(req);
        out["ok"] = true;
    } else if (req.contains("login")) {
        loginPassword(req.value("user").toString(), req.value("password").toString(), req.value("homeserver").toString());
        out["ok"] = true;
    } else {
        out["error"] = QStringLiteral("unknown request");
    }
    return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

void Rustrx::command(const QVariantMap &cmd)
{
    // one call at a time: no Element Call while a classic call runs (two
    // audio paths at once)
    if (cmd.value("cmd").toString() == QLatin1String("call_start") && m_voip->state() != QLatin1String("idle")) {
        qInfo() << "call_start refused: a classic call is going on";
        return;
    }
    // the emote pictures live in the media folder
    if (cmd.value("cmd").toString() == QLatin1String("clear_media")) {
        m_timeline->clearEmotes();
        m_thread->clearEmotes();
        m_media->clearEmotes();
        m_mediaClearAccount = m_cur->key;
    }
    commandTo(m_cur->key, cmd);
}

// The push pause: with push registered (Foghorn brings a notification for
// each message), an app left out of front (a cover, or the screen off)
// stops its sync after Keys::kPushPauseAfterMs instead of syncing all the
// time; a push, the front or the safety check starts it again. The core
// refuses while a call, a live location share or a send needs the sync
// (sync_pause). The stand-in and a push-woken process never pause.
bool Rustrx::pushPauseFront() const
{
    return qGuiApp && qGuiApp->applicationState() == Qt::ApplicationActive
            && !(m_callState && m_callState->screenLocked());
}

bool Rustrx::pushPauseWanted(const Account *a) const
{
    return PushPause::wanted(pushPause(), a->loggedIn, a->classicSync, windowless(),
                             a->push && a->push->available() && a->push->enabled() && a->push->registered());
}

// the switch in Settings > App > Notifications (on by default): off, a
// paused sync runs again at once and none pauses after
bool Rustrx::pushPause() const
{
    return m_settings.value(QLatin1String(Keys::kPushPause), Keys::kPushPauseDefault).toBool();
}

void Rustrx::setPushPause(bool on)
{
    if (on == pushPause())
        return;
    m_settings.setValue(QLatin1String(Keys::kPushPause), on);
    if (!on) {
        m_pushPause->stop();
        for (Account *a : m_accounts)
            if (a->syncPaused)
                pushPauseResume(a, "switched off");
    } else {
        pushPauseUpdate();
    }
    emit settingsChanged();
}

void Rustrx::pushPauseUpdate()
{
    if (pushPauseFront()) {
        m_pushPause->stop();
        for (Account *a : m_accounts)
            if (a->syncPaused)
                pushPauseResume(a, "in front");
        return;
    }
    for (const Account *a : m_accounts) {
        if (pushPauseWanted(a)) {
            if (!m_pushPause->isActive())
                m_pushPause->start();
            return;
        }
    }
}

void Rustrx::pushPauseNow()
{
    if (pushPauseFront())
        return;
    for (Account *a : m_accounts) {
        if (a->syncPaused || !pushPauseWanted(a))
            continue;
        qInfo() << "push pause: asking account" << a->key;
        commandTo(a->key, { { "cmd", "sync_pause" } });
    }
}

void Rustrx::pushPauseResume(Account *a, const char *why)
{
    qInfo() << "push pause: resuming account" << a->key << "for" << why;
    commandTo(a->key, { { "cmd", "sync_resume" } });
}

void Rustrx::commandTo(int key, const QVariantMap &cmd)
{
    Account *a = account(key);
    if (!a) {
        qWarning().noquote() << "command" << cmd.value("cmd").toString() << "for no account" << key;
        return;
    }
    const QByteArray json = QJsonDocument(QJsonObject::fromVariantMap(cmd)).toJson(QJsonDocument::Compact);
    const int rc = rustrx_command_to(a->core, json.constData());
    // one line per command in the log (the core's own is at debug), the
    // frequent ones only when they fail; the password is not part of the message
    static const QStringList frequent{ QStringLiteral("paginate_back"), QStringLiteral("mark_read"),
                                       QStringLiteral("get_media"), QStringLiteral("typing"),
                                       QStringLiteral("fetch_emote"), QStringLiteral("save_draft"),
                                       QStringLiteral("image_packs"), QStringLiteral("url_preview"),
                                       QStringLiteral("media_more"), QStringLiteral("room_settings"),
                                       QStringLiteral("get_presence"), QStringLiteral("set_presence"),
                                       QStringLiteral("live_location_beacon") };
    const QString command = cmd.value("cmd").toString();
    if (rc)
        qWarning().noquote() << "command" << command << "account" << key << "rc" << rc;
    else if (!frequent.contains(command))
        qInfo().noquote() << "command" << command << "account" << key;
}

void Rustrx::loginPassword(const QString &user, const QString &password, const QString &homeserver)
{
    // one login at a time (the core refuses a second one too, audit K11)
    if (m_cur->loggingIn)
        return;
    keyBeforeLogin();
    m_cur->loggingIn = true;
    emit stateChanged();
    command({{"cmd", "login_password"}, {"user", user}, {"password", password}, {"homeserver", homeserver}});
}

void Rustrx::loginSso(const QString &user, const QString &homeserver, const QString &idp,
                      const QString &donePage)
{
    if (m_cur->loggingIn)
        return;
    keyBeforeLogin();
    m_cur->loggingIn = true;
    emit stateChanged();
    m_cur->browserLogin = true;
    QVariantMap cmd{{"cmd", "login_sso"}, {"user", user}, {"homeserver", homeserver}, {"done_page", donePage}};
    if (!idp.isEmpty())
        cmd.insert("idp", idp);
    command(cmd);
}

void Rustrx::loginOauth(const QString &user, const QString &homeserver, bool signup,
                        const QString &donePage)
{
    if (m_cur->loggingIn)
        return;
    keyBeforeLogin();
    m_cur->loggingIn = true;
    emit stateChanged();
    m_cur->browserLogin = true;
    command({{"cmd", "login_oauth"}, {"user", user}, {"homeserver", homeserver}, {"signup", signup},
             {"done_page", donePage}});
}

void Rustrx::loginQr(const QString &user, const QString &homeserver)
{
    if (m_cur->loggingIn)
        return;
    keyBeforeLogin();
    m_cur->loggingIn = true;
    emit stateChanged();
    command({{"cmd", "login_qr"}, {"user", user}, {"homeserver", homeserver}});
}

void Rustrx::setClassicSync(bool classic)
{
    if (classic == m_cur->classicSync)
        return;
    qInfo() << "accounts: classic sync" << classic << "for account" << m_cur->key;
    command({{"cmd", "set_classic_sync"}, {"classic", classic}});
}

bool Rustrx::readQr(QObject *grab, const QString &verificationFlow)
{
    auto *result = qobject_cast<QQuickItemGrabResult *>(grab);
    if (!result)
        return false;
    const QImage image = result->image().convertToFormat(QImage::Format_Grayscale8);
    if (image.isNull())
        return false;
    // a login code is some 150 bytes; room to spare for other codes
    QByteArray data(4096, Qt::Uninitialized);
    const int len = rustrx_decode_qr(image.constBits(), image.width(), image.height(), image.bytesPerLine(),
                                     reinterpret_cast<uchar *>(data.data()), data.size());
    if (len <= 0)
        return false;
    data.truncate(len);
    if (!verificationFlow.isEmpty()) {
        command({{"cmd", "verification_scan_qr"}, {"flow_id", verificationFlow},
                 {"data", QString::fromLatin1(data.toBase64())}});
        return true;
    }
    // logged out, the code is a login (login_scanned)
    if (!m_cur->loggedIn)
        keyBeforeLogin();
    command({{"cmd", "qr_scanned"}, {"data", QString::fromLatin1(data.toBase64())}});
    return true;
}

QString Rustrx::readQrText(QObject *grab)
{
    auto *result = qobject_cast<QQuickItemGrabResult *>(grab);
    if (!result)
        return QString();
    const QImage image = result->image().convertToFormat(QImage::Format_Grayscale8);
    if (image.isNull())
        return QString();
    QByteArray data(4096, Qt::Uninitialized);
    const int len = rustrx_decode_qr(image.constBits(), image.width(), image.height(), image.bytesPerLine(),
                                     reinterpret_cast<uchar *>(data.data()), data.size());
    if (len <= 0)
        return QString();
    data.truncate(len);
    // a verification's or a login's code is bytes, not text: none of it
    const QString text = QString::fromUtf8(data).trimmed();
    if (text.toUtf8() != data.trimmed() || text.contains(QChar::ReplacementCharacter))
        return QString();
    return text;
}

void Rustrx::askPresence(const QString &userId)
{
    if (!m_cur->loggedIn || m_cur->classicSync || windowless())
        return;
    if (m_presence->claim(userId))
        commandTo(m_cur->key, { { "cmd", "get_presence" }, { "user_id", userId } });
}

void Rustrx::probeServer(const QString &user, const QString &homeserver)
{
    command({{"cmd", "probe_server"}, {"user", user}, {"homeserver", homeserver}});
}

void Rustrx::openRoom(const QString &roomId, const QStringList &hide)
{
    if (m_openRoomId != roomId) {
        m_roomPerf.start();
        m_roomPerfStage = 1;
        qCDebug(Perf::category).noquote().nospace() << "perf: room_open t=" << Perf::ms() << " room=" << roomId;
        m_timeline->clear();
        m_openRoomId = roomId;
        emit openRoomChanged();
    }
    m_openHide = hide;
    command({{"cmd", "open_room"}, {"room_id", roomId}, {"hide", hide}});
    askDmPresence(m_cur, m_cur->lists->roomInfo(roomId));
}

void Rustrx::reopenAfterRebuild()
{
    if (m_openRoomId.isEmpty())
        return;
    // from the newest, as at an open: the rows of the old client go
    m_timeline->clear();
    command({ { "cmd", "open_room" }, { "room_id", m_openRoomId }, { "hide", m_openHide } });
    if (!m_threadRoot.isEmpty()) {
        m_thread->clear();
        command({ { "cmd", "open_thread" }, { "room_id", m_openRoomId }, { "thread_root", m_threadRoot } });
    }
}

void Rustrx::askDmPresence(Account *a, const QVariantMap &row)
{
    if (!a || !a->loggedIn || a->classicSync || windowless() || !row.value(QStringLiteral("is_dm")).toBool())
        return;
    const QString user = row.value(QStringLiteral("dm_user")).toString();
    if (m_presence->claim(user))
        commandTo(a->key, { { "cmd", "get_presence" }, { "user_id", user } });
}

void Rustrx::askRecentDmPresence(Account *a)
{
    if (!a || !a->loggedIn || a->classicSync || windowless() || a->firstRooms)
        return;
    for (const QString &user : Presence::recentDmUsers(a->lastRooms, Presence::kRecentDms))
        if (m_presence->claim(user))
            commandTo(a->key, { { "cmd", "get_presence" }, { "user_id", user } });
}

void Rustrx::openRoomAt(const QString &roomId, const QString &eventId, const QStringList &hide)
{
    if (m_openRoomId != roomId || eventId.isEmpty())
        return;
    // the live rows go: what comes next is the focused timeline's
    m_timeline->clear();
    command({ { "cmd", "open_room" }, { "room_id", roomId }, { "hide", hide }, { "at_event", eventId } });
}

void Rustrx::closeRoom()
{
    if (m_openRoomId.isEmpty())
        return;
    command({{"cmd", "close_room"}});
    m_openRoomId.clear();
    m_timeline->clear();
    emit openRoomChanged();
    m_trim->start();
}

void Rustrx::openThread(const QString &roomId, const QString &root)
{
    m_threadRoot = root;
    m_thread->clear();
    command({ { "cmd", "open_thread" }, { "room_id", roomId }, { "thread_root", root } });
}

void Rustrx::closeThread()
{
    m_threadRoot.clear();
    m_thread->clear();
    command({ { "cmd", "close_thread" } });
}

// the gallery empty, for the room given (none: closed)
void Rustrx::resetGallery(const QString &roomId)
{
    m_galleryRoomId = roomId;
    m_galleryPictures->clear();
    m_galleryFiles->clear();
    m_galleryLoaded = false;
    m_galleryLoading = false;
    m_galleryMore = false;
    emit galleryChanged();
}

void Rustrx::openMedia(const QString &roomId)
{
    resetGallery(roomId);
    command({ { "cmd", "open_media" }, { "room_id", roomId } });
}

void Rustrx::mediaMore()
{
    if (m_galleryRoomId.isEmpty() || m_galleryLoading || !m_galleryMore)
        return;
    // at once, so a list scrolled to its end asks once
    m_galleryLoading = true;
    emit galleryChanged();
    command({ { "cmd", "media_more" }, { "room_id", m_galleryRoomId } });
}

void Rustrx::closeMedia()
{
    if (m_galleryRoomId.isEmpty())
        return;
    resetGallery(QString());
    command({ { "cmd", "close_media" } });
}

QVariantMap Rustrx::linkPreview(const QString &roomId, const QString &url)
{
    const auto known = m_previews.constFind(url);
    if (known != m_previews.constEnd())
        return known.value();
    if (m_previewsAsked.contains(url))
        return QVariantMap();
    // a long run's: from the start again (the rows on screen keep theirs)
    if (m_previewsAsked.size() >= Keys::kPreviewsKept)
        forgetPreviews();
    // the setting, checked again by the core: an encrypted room's link (or
    // one whose encryption is not known) goes out only with "everywhere"
    const QString mode = PrivateStore::instance()
            ? PrivateStore::instance()->value(QStringLiteral("linkPreviews")).toString()
            : PrivateStore::defaultValue(QStringLiteral("linkPreviews")).toString();
    if (mode == QLatin1String("off"))
        return QVariantMap();
    // restricted mode: never in an encrypted room (the core holds it too)
    if (mode != QLatin1String("everywhere") || restrictedMode()) {
        const QVariantMap info = roomInfo(roomId);
        if (!info.contains(QStringLiteral("encrypted")) || info.value(QStringLiteral("encrypted")).toBool())
            return QVariantMap();
    }
    m_previewsAsked.insert(url);
    command({ { "cmd", "url_preview" }, { "room_id", roomId }, { "link", url }, { "mode", mode } });
    return QVariantMap();
}

void Rustrx::pushAutoSave(Account *a)
{
    PrivateStore *store = PrivateStore::instance();
    auto value = [store](const char *key) {
        const QString k = QLatin1String(key);
        return store ? store->value(k) : PrivateStore::defaultValue(k);
    };
    commandTo(a->key, { { "cmd", "auto_save_config" }, { "on", value("autoSave").toBool() },
                        { "since", value("autoSaveSince").toLongLong() },
                        { "autoload", value("mediaAutoload").toString() },
                        { "max_bytes", Keys::kAutoSaveMaxBytes }, { "staging_dir", Media::stagingRoot() } });
}

void Rustrx::forgetPreviews()
{
    m_previews.clear();
    m_previewsAsked.clear();
}

void Rustrx::sendText(const QString &roomId, const QString &body, const QString &replyTo,
                      const QVariantMap &emotes, const QString &threadRoot, const QVariantMap &options)
{
    QVariantMap cmd{{"cmd", "send_text"}, {"room_id", roomId}, {"body", body}};
    if (options.contains("markdown"))
        cmd.insert("markdown", options.value("markdown").toBool());
    if (options.value("emote").toBool())
        cmd.insert("emote", true);
    // /notice (commands.js)
    if (options.value("notice").toBool())
        cmd.insert("notice", true);
    // a chat effect's msgtype (commands.js, /confetti and the like); the
    // core takes only Element's six
    if (!options.value("effect").toString().isEmpty())
        cmd.insert("effect", options.value("effect").toString());
    if (!options.value("mentions").toList().isEmpty())
        cmd.insert("mentions", options.value("mentions"));
    if (!options.value("rooms").toList().isEmpty())
        cmd.insert("rooms", options.value("rooms"));
    if (!threadRoot.isEmpty())
        cmd.insert("thread_root", threadRoot);
    if (!replyTo.isEmpty())
        cmd.insert("reply_to", replyTo);
    if (!emotes.isEmpty())
        cmd.insert("emotes", emotes);
    command(cmd);
}

QString Rustrx::emojify(const QString &html, int height) const
{
    return Twemoji::inHtml(html, height);
}

QString Rustrx::emojiUrl(const QString &emoji) const
{
    return Twemoji::url(emoji);
}

QString Rustrx::twemojiPicture(const QString &emoji) const
{
    return Twemoji::picture(emoji);
}

bool Rustrx::twemoji() const
{
    return Twemoji::enabled();
}

void Rustrx::setTwemoji(bool on)
{
    if (on == Twemoji::enabled())
        return;
    Twemoji::setEnabled(on);
    m_timeline->redraw();
    m_thread->redraw();
    emit twemojiChanged();
}

// the media side, kept in Media
QString Rustrx::emotePath(const QString &mxc)
{
    return m_media->emotePath(mxc);
}

QVariantList Rustrx::systemTones() const
{
    QVariantList out;
    const QDir dir(QStringLiteral("/usr/share/sounds/jolla-ringtones/stereo"));
    const QStringList names = dir.entryList({ QStringLiteral("*.ogg"), QStringLiteral("*.wav"), QStringLiteral("*.mp3") },
                                            QDir::Files, QDir::Name);
    for (const QString &n : names)
        out << QVariantMap{ { "filePath", dir.filePath(n) }, { "fileName", n }, { "displayName", QString() } };
    return out;
}

QString Rustrx::notificationIcon(const QString &path, qreal radius) const
{
    return RoundAvatar::cachedFile(path, radius,
                                   QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QLatin1Char('/') + QLatin1String(Keys::kNotifyIconDir),
                                   Keys::kNotifyIconKeep);
}

void Rustrx::checkDevMode()
{
    const bool on = QFile::exists(m_dataDir + QLatin1Char('/') + QLatin1String(Keys::kDevCommandsFlag));
    if (on == m_devMode)
        return;
    m_devMode = on;
    qInfo() << "dev mode" << (on ? "on" : "off");
    emit devModeChanged();
}

QString Rustrx::picture(const QString &path) const
{
    const QString local = Media::localPath(path);
    if (local.isEmpty())
        return QString();
    return m_pictures.ok(local) ? QStringLiteral("file://") + local : QString::fromLatin1(PixelGate::kRefusedUrl);
}

bool Rustrx::copyPicture(const QString &path) const
{
    const QString local = Media::localPath(path);
    if (local.isEmpty() || !m_pictures.ok(local))
        return false;
    QImageReader reader(local);
    reader.setAutoTransform(true);
    const QImage image = reader.read();
    if (image.isNull())
        return false;
    QGuiApplication::clipboard()->setImage(image);
    return true;
}

bool Rustrx::isPicture(const QString &path) const
{
    QFile f(Media::localPath(path));
    return f.open(QIODevice::ReadOnly) && !PixelGate::pictureFormat(f.peek(12)).isEmpty();
}

bool Rustrx::mayOpen(const QString &path) const
{
    return OpenCheck::mayOpen(Media::localPath(path));
}

bool Rustrx::decodeVideoFor(const QString &path)
{
    bool software = false;
    if (!path.isEmpty()) {
        QFile file(Media::localPath(path));
        if (file.open(QIODevice::ReadOnly)) {
            const Mp4::Info info = Mp4::read(file);
            software = Mp4::needsSoftwareH264(info);
            qInfo().noquote() << "video:" << info.videoCodec << "profile" << info.videoProfile << (software ? "software" : "");
        }
    }
    GstGuard::softwareVideo(software);
    return software;
}

void Rustrx::notePosted(int account, const QString &roomId, const QString &eventId, const QStringList &emoji)
{
    m_posted.roomPosted(account, roomId, eventId, emoji);
}

void Rustrx::noteClosed(int account, const QString &roomId)
{
    m_posted.roomClosed(account, roomId);
}

void Rustrx::replyGaveUp(int account, const QString &roomId)
{
    qInfo() << "notification: reply without an answer in time, not sent; account" << account;
    emit replyFailed(roomId, QString(), false, account);
}

void Rustrx::noteStandInLine(bool up)
{
    if (up && m_handover.standIn())
        m_standInLine.posted();
    else
        m_standInLine.closed(QDateTime::currentMSecsSinceEpoch());
}

void Rustrx::noteRinging(int account, const QString &roomId, const QString &eventId, int forMs)
{
    m_posted.ringPosted(account, roomId, eventId, forMs);
}

void Rustrx::noteRingEnded(int account, const QString &roomId)
{
    m_posted.ringEnded(account, roomId);
}

int Rustrx::ringLeftMs(int account, const QString &roomId) const
{
    return int(qMin(m_posted.ringLeft(account, roomId), qint64(std::numeric_limits<int>::max())));
}

// A call rings in a window-less process (the stand-in, a push-woken one):
// with its notification up, the app is started at once with the ringing
// call (Voip::ringing, set on each change), not answered, and shows its
// call page (the author's spec, 2026-11-27); an Element Call ring the app
// takes over from the notification (adoptRing). This process leaves.
void Rustrx::ringPosted(bool ring)
{
    if (!ring || (!m_handover.standIn() && !m_handover.pushWake()) || m_leaving)
        return;
    qInfo() << "stand-in: a call rings, starting the app with it";
    Perf::mark("ring_handover");
    m_handover.handOver();
}

void Rustrx::answerRing(int account, const QString &roomId)
{
    if (m_posted.rings(account, roomId))
        answerIn(account, roomId);
}

void Rustrx::declineRing(int account, const QString &roomId, const QString &eventId)
{
    if (m_posted.mayDecline(account, roomId, eventId))
        declineIn(account, roomId, eventId);
}

bool Rustrx::markHandedRing(int key, const QString &roomId, const QString &how)
{
    if (m_handover.standIn() || m_handover.pushWake())
        return false;
    // taken from the file at the first login, its account not logged in yet
    if (!m_pendingVoip.isEmpty()) {
        if (m_pendingVoip.value("account").toInt() != key || m_pendingVoip.value("room_id").toString() != roomId)
            return false;
        m_pendingVoip.insert(how, true);
        return true;
    }
    return m_handover.markPendingVoip(key, roomId, how);
}

void Rustrx::setRoomAvatar(const QString &roomId, const QString &path)
{
    m_media->setRoomAvatar(roomId, path);
}

void Rustrx::setOwnAvatar(const QString &path)
{
    m_media->setOwnAvatar(path);
}

void Rustrx::addEmojiFrom(const QString &path, const QString &shortcode, const QVariantMap &pack)
{
    m_media->addEmojiFrom(path, shortcode, pack);
}

QVariantMap Rustrx::newCameraMedia() const
{
    return NewMedia::newest(NewMedia::cameraDirs(false), NewMedia::cameraDirs(true),
                            QDateTime::currentMSecsSinceEpoch(), Keys::kNewMediaAgeMs);
}

QString Rustrx::emojiCropPath() const
{
    return m_media->emojiCropPath();
}

void Rustrx::dropEmojiCrop(const QString &path)
{
    m_media->dropEmojiCrop(path);
}

void Rustrx::checkEmojiCrop(const QString &path)
{
    m_media->checkEmojiCrop(path);
}

void Rustrx::setOwnRoomAvatar(const QString &roomId, const QString &path)
{
    m_media->setOwnRoomAvatar(roomId, path);
}

void Rustrx::sendFile(const QString &roomId, const QString &path, const QString &caption,
                      const QString &threadRoot, bool spoiler)
{
    // the account named now: a video made smaller goes minutes later, when
    // another account may be shown
    m_media->sendFile(roomId, path, caption, threadRoot, m_cur->key, spoiler);
}

void Rustrx::sendGallery(const QString &roomId, const QStringList &paths, const QString &caption,
                         const QString &threadRoot, bool spoiler)
{
    m_media->sendGallery(roomId, paths, caption, threadRoot, m_cur->key, spoiler);
}

void Rustrx::sendVoice(const QString &roomId, const QString &path, qint64 durationMs, const QString &caption,
                       const QString &replyTo)
{
    m_media->sendVoice(roomId, path, durationMs, caption, replyTo);
}

void Rustrx::getMedia(const QString &roomId, const QString &eventId, bool thumb, int index)
{
    m_media->getMedia(roomId, eventId, thumb, index);
}

void Rustrx::exportMedia(const QString &roomId, const QString &eventId, int index)
{
    m_media->exportMedia(roomId, eventId, index);
}

QString Rustrx::formatTime(const QVariant &ms) const
{
    const QTime t = QDateTime::fromMSecsSinceEpoch(ms.toLongLong()).time();
    return QLocale::system().toString(t, ClockFormat::pattern(hours24()));
}

bool Rustrx::verifiedIn(int account, const QString &userId) const
{
    const Account *a = account < 0 ? m_cur : this->account(account);
    return a && a->verifiedUsers.contains(userId);
}

QString Rustrx::systemTimeZone() const
{
    return QString::fromUtf8(QTimeZone::systemTimeZoneId());
}

QString Rustrx::timeIn(const QString &timeZone) const
{
    const QTimeZone zone(timeZone.toUtf8());
    if (!zone.isValid())
        return QString();
    const QTime t = QDateTime::currentDateTimeUtc().toTimeZone(zone).time();
    return QLocale::system().toString(t, ClockFormat::pattern(hours24()));
}

bool Rustrx::hours24() const
{
    return ClockFormat::is24(m_timeFormat->value());
}

QString Rustrx::formatDate(const QVariant &ms) const
{
    const QDate d = QDateTime::fromMSecsSinceEpoch(ms.toLongLong()).date();
    // "Today" and "Yesterday" are QML's (app.dayLabel): qtTrId from here came
    // back as the raw id on the phone while every QML qsTrId resolved.
    return d.toString(Qt::DefaultLocaleLongDate);
}

// Drafts live in the core's store (encrypted where the store is); this is
// the copy QML reads at once, filled as rooms open ("draft").
// a room's drafts and its threads' in one table
static QString draftKey(const QString &roomId, const QString &rootId)
{
    return rootId.isEmpty() ? roomId : roomId + QLatin1Char(' ') + rootId;
}

QString Rustrx::draft(const QString &roomId, const QString &rootId) const
{
    return m_cur->drafts.value(draftKey(roomId, rootId));
}

void Rustrx::setDraft(const QString &roomId, const QString &text, const QString &rootId)
{
    const QString key = draftKey(roomId, rootId);
    if (m_cur->drafts.value(key) == text)
        return;
    if (text.trimmed().isEmpty())
        m_cur->drafts.remove(key);
    else
        m_cur->drafts.insert(key, text);
    QVariantMap c{ { "cmd", "save_draft" }, { "room_id", roomId }, { "text", text.trimmed().isEmpty() ? QString() : text } };
    if (!rootId.isEmpty())
        c.insert(QStringLiteral("thread_root"), rootId);
    command(c);
}

static bool isLoginCommand(const QString &cmd)
{
    return cmd == QLatin1String("login_password") || cmd == QLatin1String("login_sso")
            || cmd == QLatin1String("login_oauth") || cmd == QLatin1String("login_qr");
}

void Rustrx::handleEvent(const QVariantMap &ev)
{
    const QString type = ev.value("ev").toString();
    // queued before the core stopped (BusLeave): only its log still counts
    if (m_leaving && type != QLatin1String("log"))
        return;
    if (type == QLatin1String("log")) {
        // the core's own log, routed here because the sandbox drops its stderr
        // the core's own level is in the line (WARN/INFO/...); warn only on its warnings
        const QString line = ev.value("line").toString();
        // (an ERROR line starts with its level, WARN and INFO with a space)
        if (line.contains(QLatin1String(" WARN ")) || line.startsWith(QLatin1String("ERROR ")) || line.contains(QLatin1String(" ERROR ")))
            qWarning().noquote() << "core:" << line;
        else if (line.contains(QLatin1String(" rustrx::perf: ")))
            qCDebug(Perf::category).noquote() << "core:" << line;
        else
            qInfo().noquote() << "core:" << line;
        return;
    }
    Account *a = account(ev.value("account").toInt());
    if (!a)
        return;
    if (type == QLatin1String("ready") || type == QLatin1String("logged_in") || type == QLatin1String("sync_state")
            || (type == QLatin1String("rooms") && a->firstRooms))
        qInfo().noquote() << "startup:" << type << "account" << a->key << "after" << m_since.elapsed() << "ms,"
                          << Perf::ms() << "ms since main";
    if ((type == QLatin1String("ready") || type == QLatin1String("logged_in"))
            && ev.value("proto").toInt() != Keys::kProto)
        qWarning() << "core speaks protocol" << ev.value("proto").toInt() << "the UI expects" << Keys::kProto;
    handleAccountEvent(a, type, ev);
    // every account's: a person is the same in each
    if (type == QLatin1String("presence")) {
        m_presence->take(ev);
        return;
    }
    // every account's: our own live location share, from whichever account
    // runs it (no position in it, nor in the log)
    if (type == QLatin1String("live_location")) {
        emit liveLocation(a->key, ev);
        return;
    }
    // every account's: the search across rooms asks each one in the merged
    // view (GlobalSearchPage); the answer names its account
    if (type == QLatin1String("message_search")) {
        // counts only: the term is never logged (the core's search_device
        // and search_server lines carry the times)
        qCDebug(Perf::category).noquote().nospace() << "perf: message_search t=" << Perf::ms() << " ask=" << ev.value("ask").toLongLong()
                << " account=" << a->key << " source=" << ev.value("source").toString() << " hits=" << ev.value("hits").toList().size();
        emit messageSearch(ev);
        return;
    }
    // every account's: a verification. A request to an account not shown
    // gets its notification, and a flow goes on while its account is not
    // shown (0.9.4 F28: dropped here before, so two accounts on this phone
    // could never verify each other); the pages filter by account
    if (type == QLatin1String("verification")) {
        emit verification(ev);
        return;
    }
    if (type == QLatin1String("sas")) {
        emit sas(ev);
        return;
    }
    if (type == QLatin1String("qr_verification")) {
        emit qrVerification(ev);
        return;
    }
    // the rest answers what the shown account's pages asked for
    if (a != m_cur)
        return;
    if (type == QLatin1String("server_info")) {
        emit serverInfo(ev);
    } else if (type == QLatin1String("register_step")) {
        emit registerStep(ev);
    } else if (type == QLatin1String("password_reset")) {
        emit passwordReset(ev);
    } else if (type == QLatin1String("timeline")) {
        if (ev.value("room_id").toString() == m_openRoomId) {
            const int before = m_timeline->rowCount();
            perfEvent(ev, "timeline");
            if (m_timeline->applyTimeline(ev))
                command({ { "cmd", "timeline_resync" }, { "room_id", m_openRoomId } });
            if (m_roomPerfStage == 1) {
                m_roomPerfStage = 2;
                qCDebug(Perf::category).noquote().nospace() << "perf: room_snapshot t=" << Perf::ms()
                        << " open_ms=" << m_roomPerf.elapsed() << " items=" << ev.value("order").toList().size();
            }
            if (m_roomPerfStage == 2 && before == 0 && m_timeline->rowCount() > 0) {
                m_roomPerfStage = 0;
                qCDebug(Perf::category).noquote().nospace() << "perf: room_rows t=" << Perf::ms()
                        << " open_ms=" << m_roomPerf.elapsed() << " rows=" << m_timeline->rowCount();
            }
        }
    } else if (type == QLatin1String("media")) {
        // staged: into the folder for its kind first (media_placed)
        if (ev.value("exported").toBool())
            m_media->exported(ev.value("event_id").toString(), ev.value("path").toString(), ev.value("voice").toBool());
        else {
            // a gallery message's item under its own key (TimelineModel::galleryKey)
            const QVariant index = ev.value("index");
            const QString key = index.isNull() || !index.isValid()
                    ? ev.value("event_id").toString()
                    : TimelineModel::galleryKey(ev.value("event_id").toString(), index.toInt());
            m_timeline->setMediaPath(key, ev.value("thumb").toBool(), ev.value("path").toString());
            if (!m_threadRoot.isEmpty())
                m_thread->setMediaPath(key, ev.value("thumb").toBool(), ev.value("path").toString());
            if (m_galleryRoomId == ev.value("room_id").toString())
                for (TimelineModel *model : { m_galleryPictures, m_galleryFiles })
                    model->setMediaPath(key, ev.value("thumb").toBool(), ev.value("path").toString());
        }
    } else if (type == QLatin1String("emote")) {
        const QString mxc = ev.value("mxc").toString(), path = ev.value("path").toString();
        // too large to decode (UC3): it stays its name, as one not fetched
        if (!m_pictures.ok(path))
            return;
        m_timeline->setEmotePath(mxc, path);
        m_thread->setEmotePath(mxc, path);
        m_media->emoteArrived(mxc, path);
    } else if (type == QLatin1String("room_media")) {
        // the open media page's room only (a late answer for one closed is dropped)
        if (ev.value("room_id").toString() == m_galleryRoomId) {
            m_galleryPictures->setItems(ev.value("pictures").toList());
            m_galleryFiles->setItems(ev.value("files").toList());
            m_galleryLoaded = true;
            m_galleryLoading = ev.value("loading").toBool();
            m_galleryMore = ev.value("more").toBool();
            emit galleryChanged();
        }
    } else if (type == QLatin1String("url_preview")) {
        const QString url = ev.value("link").toString();
        QVariantMap p;
        p.insert(QStringLiteral("title"), ev.value("title").toString());
        p.insert(QStringLiteral("site"), ev.value("site").toString());
        // a picture too large to decode (UC3) is left out, as an emote's
        const QString image = ev.value("image_path").toString();
        if (!image.isEmpty() && m_pictures.ok(image))
            p.insert(QStringLiteral("image_path"), image);
        // one asked since the last forgetPreviews only
        if (m_previewsAsked.contains(url)) {
            m_previews.insert(url, p);
            emit linkPreviewArrived(url);
        }
    } else if (type == QLatin1String("thread_list")) {
        emit threadList(ev.value("room_id").toString(), ev.value("threads").toList(), ev.value("loading").toBool());
    } else if (type == QLatin1String("thread_timeline")) {
        if (ev.value("thread_root").toString() == m_threadRoot) {
            perfEvent(ev, "thread_timeline");
            if (m_thread->applyTimeline(ev))
                command({ { "cmd", "timeline_resync" }, { "room_id", ev.value("room_id").toString() },
                          { "thread_root", m_threadRoot } });
        }
    } else if (type == QLatin1String("space_rooms")) {
        emit spaceRooms(ev.value("space_id").toString(), ev.value("rooms").toList(), ev.value("loading").toBool());
    } else if (type == QLatin1String("room_preview")) {
        emit roomPreview(ev);
    } else if (type == QLatin1String("knocked")) {
        emit knocked(ev.value("room_id").toString());
    } else if (type == QLatin1String("knock_withdrawn")) {
        emit knockWithdrawn(ev.value("room_id").toString());
    } else if (type == QLatin1String("room_link")) {
        emit roomLink(ev.value("room_id").toString(), ev.value("link").toString());
    } else if (type == QLatin1String("calls_allowed")) {
        emit callsAllowed(ev.value("room_id").toString());
    } else if (type == QLatin1String("calls_closed")) {
        emit callsClosed(ev.value("room_id").toString(), ev.value("own_blocked").toBool());
    } else if (type == QLatin1String("image_packs")) {
        if (ev.value("room_id").toString() == m_openRoomId)
            qCDebug(Perf::category).noquote().nospace() << "perf: room_packs t=" << Perf::ms()
                    << " open_ms=" << m_roomPerf.elapsed() << " packs=" << ev.value("packs").toList().size();
        emit imagePacks(ev.value("room_id").toString(), ev.value("packs").toList());
    } else if (type == QLatin1String("emote_added")) {
        emit emoteAdded(ev.value("shortcode").toString(), ev.value("room_id").toString());
    } else if (type == QLatin1String("pack_list")) {
        emit packList(ev);
    } else if (type == QLatin1String("pack_changed")) {
        emit packChanged(ev.value("pack").toMap());
    } else if (type == QLatin1String("pack_enabled")) {
        emit packEnabled(ev);
    } else if (type == QLatin1String("open_url")) {
        emit browserUrl(ev.value("url").toString());
    } else if (type == QLatin1String("identity_reset_approval")) {
        emit identityResetApproval(ev.value("url").toString());
    } else if (type == QLatin1String("error")) {
        const QString cmd = ev.value("cmd").toString();
        // a command this core does not know: the QML came from an update
        // installed under this process (InstallCheck.h). Said as that, not
        // as serde's list; the page that sent it still hears of the failure
        if (InstallCheck::unknownCommand(cmd, ev.value("message").toString())) {
            qWarning().noquote() << "core error: the core does not know" << cmd << "- installed files changed under this process";
            setOutdated();
        }
        // the server check's refusal (an http server, NET-3) is the login
        // page's to word, as a login's
        if (cmd == QLatin1String("probe_server") && ev.contains(QStringLiteral("reason")))
            emit loginError(ev.value("message").toString(), ev);
        else if (ev.value(QStringLiteral("reason")).toString() == QLatin1String("send_held"))
            emit sendHeldRefused();
        else if (!isLoginCommand(cmd) && cmd != QLatin1String("voip_send"))
            emit errorOccurred(cmd, ev.value("message").toString());
    } else if (type == QLatin1String("identity_warnings")) {
        emit identityWarnings(ev.value("room_id").toString(), ev.value("warnings").toList());
    } else if (type == QLatin1String("room_trust")) {
        emit roomTrust(ev.value("room_id").toString(), ev.value("state").toString(), ev.value("unsigned_members").toInt());
    } else if (type == QLatin1String("room_key_discarded")) {
        emit roomKeyDiscarded(ev.value("room_id").toString());
    } else if (type == QLatin1String("own_qr")) {
        emit ownQr(ev);
    } else if (type == QLatin1String("recovery_key")) {
        emit recoveryKey(ev.value("recovery_key").toString());
    } else if (type == QLatin1String("recovery_done")) {
        emit recoveryDone();
    } else if (type == QLatin1String("members")) {
        emit members(ev.value("room_id").toString(), ev.value("members").toList());
    } else if (type == QLatin1String("devices")) {
        emit devices(ev.value("devices").toList(), ev.value("account_url").toString(), ev.value("remove_in_browser").toBool());
    } else if (type == QLatin1String("forwarded")) {
        emit forwarded(ev.value("room_id").toString(), ev.value("event_id").toString(), ev.value("to_room").toString());
    } else if (type == QLatin1String("device_deleted")) {
        emit deviceDeleted(ev.value("device_id").toString());
    } else if (type == QLatin1String("device_confirm_page")) {
        emit deviceConfirmPage(ev.value("device_id").toString(), ev.value("url").toString(), ev.value("session").toString());
    } else if (type == QLatin1String("profile")) {
        emit profile(ev);
    } else if (type == QLatin1String("dm_ready")) {
        emit dmReady(ev.value("room_id").toString(), ev.value("user_id").toString());
    } else if (type == QLatin1String("joined")) {
        emit joined(ev.value("room_id").toString());
    } else if (type == QLatin1String("log_posted")) {
        emit logPosted(ev.value("room_id").toString(), ev.value("event_id").toString());
    } else if (type == QLatin1String("qr_login")) {
        // a scanned code took this login on: the login page waits for it
        if (ev.value("state").toString() == QLatin1String("check") && !m_cur->loggingIn) {
            m_cur->loggingIn = true;
            emit stateChanged();
        }
        emit qrLogin(ev);
    } else if (type == QLatin1String("qr_grant")) {
        emit qrGrant(ev);
    } else if (type == QLatin1String("user_info")) {
        emit userInfo(ev);
    } else if (type == QLatin1String("avatar_full")) {
        emit avatarFull(ev.value("user_id").toString(), ev.value("path").toString());
    } else if (type == QLatin1String("room_polls")) {
        emit roomPolls(ev);
    } else if (type == QLatin1String("invite_rules")) {
        emit inviteRules(ev);
    } else if (type == QLatin1String("shared_rooms")) {
        emit sharedRooms(ev.value("user_id").toString(), ev.value("rooms").toList());
    } else if (type == QLatin1String("invite_unknown")) {
        emit inviteUnknown(ev);
    } else if (type == QLatin1String("member_names")) {
        emit memberNames(ev.value("room_id").toString(), ev.value("names").toMap());
    } else if (type == QLatin1String("ignored_users")) {
        emit ignoredUsers(ev.value("users").toList());
    } else if (type == QLatin1String("draft")) {
        emit draftLoaded(ev.value("room_id").toString(), ev.value("text").toString(), ev.value("thread_root").toString());
    } else if (type == QLatin1String("paginated")) {
        emit paginated(ev.value("room_id").toString(), ev.value("at_start").toBool());
    } else if (type == QLatin1String("first_page")) {
        if (ev.value("room_id").toString() == m_openRoomId)
            qCDebug(Perf::category).noquote().nospace() << "perf: room_first_page t=" << Perf::ms()
                    << " open_ms=" << (m_roomPerf.isValid() ? m_roomPerf.elapsed() : -1) << " ok=" << ev.value("ok").toBool();
        emit firstPage(ev.value("room_id").toString(), ev.value("ok").toBool());
    } else if (type == QLatin1String("paginated_forward")) {
        emit paginatedForward(ev.value("room_id").toString(), ev.value("at_end").toBool());
    } else if (type == QLatin1String("event_at_time")) {
        emit eventAtTime(ev);
    } else if (type == QLatin1String("left_rooms")) {
        emit leftRooms(ev.value("rooms").toList());
    } else if (type == QLatin1String("forgotten")) {
        // nothing in the UI waits for it (no signal since 0.9.4)
    } else if (type == QLatin1String("search_results")) {
        emit searchResults(ev);
    } else if (type == QLatin1String("room_search_results")) {
        emit roomSearchResults(ev);
    } else if (type == QLatin1String("room_settings")) {
        emit roomSettings(ev);
    } else if (type == QLatin1String("room_upgraded")) {
        emit roomUpgraded(ev.value("room_id").toString(), ev.value("replacement").toString());
    } else if (type == QLatin1String("reported")) {
        emit reported(ev);
    } else if (type == QLatin1String("space_banned")) {
        emit spaceBanned(ev);
    } else if (type == QLatin1String("space_levels")) {
        emit spaceLevels(ev);
    } else if (type == QLatin1String("join_allow")) {
        emit joinAllow(ev);
    } else if (type == QLatin1String("redact_progress")) {
        emit redactProgress(ev);
    } else if (type == QLatin1String("alias_added")) {
        emit aliasAdded(ev.value("room_id").toString(), ev.value("alias").toString());
    } else if (type == QLatin1String("typing")) {
        emit typing(ev.value("room_id").toString(), ev.value("names").toStringList(), ev.value("user_ids").toStringList());
    } else if (type == QLatin1String("notification_mode")) {
        emit notificationMode(ev.value("room_id").toString(), ev.value("mode").toString());
    } else if (type == QLatin1String("room_ring")) {
        emit roomRing(ev.value("room_id").toString(), ev.value("ring").toBool());
    } else if (type == QLatin1String("auto_delete")) {
        emit autoDelete(ev.value("room_id").toString(), ev.value("after").toString());
    } else if (type == QLatin1String("auto_save")) {
        emit autoSaveMode(ev.value("room_id").toString(), ev.value("mode").toString());
    } else if (type == QLatin1String("own_room_profile")) {
        emit ownRoomProfile(ev);
    } else if (type == QLatin1String("account_options")) {
        emit accountOptions(ev);
    } else if (type == QLatin1String("password_changed")) {
        emit passwordChanged();
    } else if (type == QLatin1String("keys_exported")) {
        emit keysExported(ev.value("path").toString());
    } else if (type == QLatin1String("storage")) {
        // the answer to "clear_media": the files are gone, the rows on
        // screen ask for their pictures again (they would stay broken
        // until a restart); not before, or a path just served would go
        if (m_mediaClearAccount == a->key) {
            m_mediaClearAccount = -1;
            QSet<QString> asked;
            for (TimelineModel *model : { m_timeline, m_thread, m_galleryPictures, m_galleryFiles }) {
                const bool gallery = model == m_galleryPictures || model == m_galleryFiles;
                for (const auto &p : model->clearMediaPaths()) {
                    const QString key = p.first + (p.second ? QLatin1String("/t") : QLatin1String("/f"));
                    if (!asked.contains(key))
                        m_media->getMedia(gallery ? m_galleryRoomId : m_openRoomId, TimelineModel::eventOfKey(p.first),
                                          p.second, TimelineModel::indexOfKey(p.first));
                    asked.insert(key);
                }
            }
            // their pictures were in the media folder too
            forgetPreviews();
        }
        emit storageInfo(ev);
    } else if (type == QLatin1String("keys_imported")) {
        emit keysImported(ev.value("imported").toInt(), ev.value("total").toInt());
    } else if (type == QLatin1String("call_url")) {
        emit callUrl(ev.value("room_id").toString(), ev.value("url").toString());
    } else if (type == QLatin1String("call_message")) {
        emit callMessage(ev.value("data").toString());
    } else if (type == QLatin1String("call_ended")) {
        emit callEnded(ev.value("room_id").toString());
    } else if (type == QLatin1String("event_source")) {
        emit eventSource(ev.value("event_id").toString(), ev.value("json").toString(), ev.value("edit").toString());
    } else if (type == QLatin1String("edit_history")) {
        emit editHistory(ev.value("event_id").toString(), ev.value("versions").toList(), ev.value("more").toBool());
    } else if (type == QLatin1String("chat_exported")) {
        emit chatExportDone(ev);
    } else if (type == QLatin1String("chat_export_stopped")) {
        emit chatExportDone(ev);
    } else if (type == QLatin1String("chat_export_progress")) {
        emit chatExportProgress(ev);
    } else if (type == QLatin1String("search_back")) {
        emit searchBack(ev);
    } else if (type == QLatin1String("session_exported")) {
        // Export keys and log out: the logout follows, and the login page
        // says where the keys are (logoutReason "session_exported")
        qInfo() << "account: keys exported before the logout," << ev.value("keys").toInt() << "keys";
    }
}

// Every account's events that change its own state: its login, sync,
// encryption, lists (and through them the notifications), drafts, its
// calls and push. The UI hears of a change only for the shown account.
void Rustrx::handleAccountEvent(Account *a, const QString &type, const QVariantMap &ev)
{
    const bool shown = a == m_cur;
    if (type == QLatin1String("ready")) {
        a->ready = true;
        a->loggedIn = ev.value("logged_in").toBool();
        a->keptUser = ev.value("kept_user").toString();
        // a saved session the store's key was missing for (Secrets' prompt
        // not answered): not a logout, the start page offers to ask again
        a->restoreFailed = ev.value("restore_failed").toBool();
        a->restoring = false;
        if (a->restoreFailed && !m_keyAsk->isActive())
            scheduleKeyAsk();
        if (shown)
            emit stateChanged();
        emit accountsChanged();
        leaveIfNobodyLoggedIn();
    } else if (type == QLatin1String("account_notifications")) {
        a->notificationsOff = !ev.value("enabled").toBool();
        a->notificationRules = ev;
        a->notificationRules.remove(QStringLiteral("ev"));
        if (shown)
            emit stateChanged();
    } else if (type == QLatin1String("media_preview_config")) {
        // every account's (MSC4278): the window keeps the app's settings in step
        emit mediaPreviewConfig(a->key, ev);
    } else if (type == QLatin1String("server_features")) {
        a->deviceLogin = ev.value("device_login").toBool();
        a->qrRendezvous = ev.value("qr_rendezvous").toBool();
        if (shown)
            emit stateChanged();
    } else if (type == QLatin1String("logged_in")) {
        a->classicSync = !ev.value("sliding_sync").toBool();
        a->logoutReason.clear();
        a->signedOff = false;
        a->restoreFailed = false;
        a->restoring = false;
        a->ready = true;
        a->loggedIn = true;
        // only a login started here makes a new device; a restore does not
        a->newLogin = a->loggingIn;
        a->loggingIn = false;
        browserLoginEnded(a);
        a->userId = ev.value("user_id").toString();
        a->homeserver = ev.value("homeserver").toString();
        // silenced before its push registers at this login
        if (a->push)
            a->push->setSilenced(accountSilent(a));
        a->storeState = ev.value("store").toString();
        // no key because another app holds Rustrx's place in Secrets: said
        // as such, not as a phone without Secrets (SEC2)
        if (a->storeState == QLatin1String("no_secrets") && m_keyState == SecretStore::Refused)
            a->storeState = QStringLiteral("secrets_refused");
        if (a->key == m_voipKey)
            m_voip->setOwnUserId(a->userId);
        // a call that rang in the stand-in, handed over with the app's start
        if (!m_handover.standIn() && !m_handover.pushWake()) {
            if (m_pendingVoip.isEmpty()) {
                const int key = m_handover.takePendingAccount();
                m_pendingVoip = m_handover.takePendingVoip();
                m_pendingVoip.insert(QStringLiteral("account"), key);
                // the room's account comes back for takePendingRoom
                m_handover.setPendingAccount(key);
            }
            if (m_pendingVoip.value("account").toInt() == a->key) {
                QVariantMap invite = m_pendingVoip;
                m_pendingVoip.clear();
                invite.remove(QStringLiteral("account"));
                if (!invite.isEmpty()) {
                    m_voipKey = a->key;
                    m_voip->setOwnUserId(a->userId);
                    if (invite.value("answer").toBool())
                        requestShow(a->key);
                    m_voip->takeRinging(invite);
                }
            }
        }
        // the own name and picture, for the account button
        commandTo(a->key, { { "cmd", "profile" } });
        if (shown) {
            emit stateChanged();
            emit encryptionChanged();
        }
        emit accountsChanged();
        a->push->loggedIn();
        // not for one push: the woken process is gone in seconds
        if (!m_handover.pushWake()) {
            a->push->checkPusher();
            // received media saved by itself, in the app and the stand-in
            pushAutoSave(a);
        }
        for (const QVariantMap &cmd : a->pendingPushes)
            commandTo(a->key, cmd);
        a->pendingPushes.clear();
        if (a->key == 0) {
            // drafts from before 0.4.7 sat in the plain settings file: into the
            // store with them, once
            m_settings.beginGroup(QLatin1String(Keys::kDrafts));
            const QStringList old = m_settings.childKeys();
            for (const QString &roomId : old)
                commandTo(0, { { "cmd", "save_draft" }, { "room_id", roomId }, { "text", m_settings.value(roomId).toString() } });
            m_settings.endGroup();
            m_settings.remove(QLatin1String(Keys::kDrafts));
            // and the thread counts the UI kept itself until 0.4.7
            m_settings.remove(QLatin1String(Keys::kThreadsSeen));
        }
    } else if (type == QLatin1String("login_error")
               || (type == QLatin1String("error") && isLoginCommand(ev.value("cmd").toString()))) {
        a->loggingIn = false;
        // the browser's answer came and failed: back to the front; not for a
        // login given up here or one that timed out, minutes later
        const QString why = ev.value("message").toString();
        browserLoginEnded(a, !why.startsWith(QLatin1String("login cancelled"))
                                 && !why.startsWith(QLatin1String("no login from the browser within")));
        if (shown) {
            emit stateChanged();
            emit loginError(ev.value("message").toString(), ev);
        }
    } else if (type == QLatin1String("auto_saved")) {
        // any account's, as they come
        m_media->autoSaved(a->key, ev.value("event_id").toString(), ev.value("path").toString(),
                           ev.value("voice").toBool());
    } else if (type == QLatin1String("media_placed")) {
        // one saved by itself is only logged
        if (ev.value("auto").toBool())
            qInfo() << "auto save: placed";
        else if (shown)
            emit mediaExported(ev.value("event_id").toString(), ev.value("path").toString());
    } else if (type == QLatin1String("restricted_mode")) {
        // a core took the switch (its client built anew where logged in):
        // the room page left open under Settings follows (its timeline task
        // went with the old client)
        qInfo() << "restricted mode: account" << a->key << (ev.value("on").toBool() ? "on" : "off");
        if (a == m_cur)
            reopenAfterRebuild();
    } else if (type == QLatin1String("send_held")) {
        // restricted mode held a message for a changed identity: the room's
        // banner and the composer say so, the error event follows
        qInfo() << "restricted mode: account" << a->key << "send held for" << ev.value("users").toList().size() << "people";
    } else if (type == QLatin1String("error")) {
        // the core logged its message already (redacted there: a file's path goes)
        qWarning().noquote() << "core error: account" << a->key << ev.value("cmd").toString();
        // a call event that did not leave: the call cannot be set up
        if (ev.value("cmd").toString() == QLatin1String("voip_send") && a->key == m_voipKey)
            m_voip->sendFailed();
    } else if (type == QLatin1String("logged_out")) {
        a->loggedIn = false;
        a->loggingIn = false;
        a->newLogin = false;
        a->push->loggedOut();
        a->pendingPushes.clear();
        a->logoutReason = ev.value("reason").toString();
        a->keptUser = ev.value("user_id").toString();
        // one the server ended keeps its lines: a tap on one asks for the login again
        a->signedOff = a->logoutReason != QLatin1String("session_expired");
        if (a->signedOff) {
            m_posted.accountGone(a->key);
            emit accountLoggedOut(a->key);
        }
        a->userId.clear();
        a->homeserver.clear();
        a->syncState = QStringLiteral("idle");
        a->verificationState = QStringLiteral("unknown");
        a->recoveryState = QStringLiteral("unknown");
        a->storeState.clear();
        a->displayName.clear();
        a->avatarPath.clear();
        a->firstRooms = true;
        a->drafts.clear();
        // the lists, the requests to join, the invitation banners
        a->lists->clear();
        a->lastRooms.clear();
        refreshMerged();
        refreshAllTargets();
        if (shown) {
            m_openRoomId.clear();
            m_timeline->clear();
            m_threadRoot.clear();
            m_thread->clear();
            closeMedia();
            forgetPreviews();
            m_media->clearEmotes();
            emit roomsLoadedChanged();
        }
        // after roomsLoadedChanged, as before the move
        a->lists->clearUnread();
        if (a->key == 0) {
            // the drafts and what was read in threads belonged to that account
            m_settings.remove(QLatin1String(Keys::kDrafts));
            m_settings.remove(QLatin1String(Keys::kThreadsSeen));
        }
        if (shown) {
            emit stateChanged();
            emit openRoomChanged();
            emit syncStateChanged();
            emit encryptionChanged();
        }
        emit accountsChanged();
        // logged out of the shown account while others stay: the next one
        // with a login is shown (one whose session the server ended stays,
        // its login page asks again)
        const bool expired = a->logoutReason == QLatin1String("session_expired");
        if (shown && !expired) {
            for (Account *other : m_accounts)
                if (other != a && other->loggedIn) {
                    requestShow(other->key);
                    break;
                }
        }
        leaveIfNobodyLoggedIn();
    } else if (type == QLatin1String("sync_state")) {
        a->syncState = ev.value("state").toString();
        // a paused service reports nothing: running means unpaused (also
        // for a new login's service, which starts unpaused)
        if (a->syncState == QLatin1String("running"))
            a->syncPaused = false;
        if (shown)
            emit syncStateChanged();
    } else if (type == QLatin1String("sync_paused")) {
        a->syncPaused = ev.value("paused").toBool();
        if (a->syncPaused) {
            a->pausedAtMs = QDateTime::currentMSecsSinceEpoch();
            if (!m_pushPauseCheck->isActive())
                m_pushPauseCheck->start();
            qInfo() << "push pause: account" << a->key << "paused";
        } else {
            const QString why = ev.value("why").toString();
            if (why.isEmpty())
                qInfo() << "push pause: account" << a->key << "syncing";
            else
                qInfo().noquote() << "push pause: account" << a->key << "not paused:" << why;
            // not now (a call, a share, a send), or running again for a push
            // or the safety check: asked again after the wait while out of front
            if (!pushPauseFront() && pushPauseWanted(a))
                m_pushPause->start();
        }
    } else if (type == QLatin1String("rooms")) {
        // the wait for the GUI thread, before this event's own work
        const qint64 queuedMs = Perf::on() ? Perf::ms() - ev.value("perf_rx").toLongLong() : 0;
        QElapsedTimer apply;
        apply.start();
        // the order and the changed rooms; a gap or a room not known asks
        // the core for the whole list (once) and applies nothing
        const RoomLists::Applied applied = a->lists->applyRooms(ev);
        if (applied == RoomLists::RoomsResync)
            commandTo(a->key, { { "cmd", "rooms_resync" } });
        if (applied != RoomLists::RoomsApplied)
            return;
        const bool first = a->firstRooms;
        a->firstRooms = false;
        // the rows as the lists keep them: unchanged ones shared with the
        // last event, which the merged view's cache and lists rely on
        a->lastRooms = a->lists->lastRooms();
        const qint64 listsUs = apply.nsecsElapsed() / 1000;
        const qint64 signalsUs = a->lists->lastSignalsUs();
        const bool listsFull = a->lists->lastFull();
        refreshMerged(ev.value("full").toBool());
        const qint64 mergedUs = apply.nsecsElapsed() / 1000 - listsUs;
        const bool mergedFull = m_mergedView && m_merged->lastFull();
        refreshAllTargets();
        if (Perf::on()) {
            // bytes: the event as sent (the order and the changed rows)
            qCDebug(Perf::category).noquote().nospace() << "perf: rooms t=" << Perf::ms() << " account=" << a->key
                    << " rooms=" << a->lastRooms.size() << " changed=" << a->lists->lastChanged()
                    << " sent=" << ev.value("items").toMap().size() << " full=" << ev.value("full").toBool()
                    << " bytes=" << ev.value("perf_bytes").toInt()
                    << " parse_us=" << ev.value("perf_parse_us").toLongLong()
                    << " queued_ms=" << queuedMs
                    << " lists_us=" << listsUs << " merged_us=" << mergedUs
                    << " targets_us=" << apply.nsecsElapsed() / 1000 - listsUs - mergedUs
                    << " merged_view=" << (m_mergedView ? 1 : 0)
                    << " signals_us=" << signalsUs << " lists_sorted=" << (listsFull ? 1 : 0)
                    << " merged_sorted=" << (mergedFull ? 1 : 0);
        }
        if (first && shown) {
            Perf::mark("rooms_applied", -1, QStringLiteral("rooms=%1").arg(a->lastRooms.size()));
            emit roomsLoadedChanged();
        }
        if (first)
            askRecentDmPresence(a);
        // settled: the shown list's length unchanged for kPerfSettleMs (the window's start only)
        if (shown && m_settle && !m_handover.standIn() && !m_handover.pushWake() && a->lastRooms.size() != m_settleCount) {
            m_settleCount = a->lastRooms.size();
            m_settle->start();
        }
    } else if (type == QLatin1String("knock_requests")) {
        a->lists->setKnockRequests(ev);
    } else if (type == QLatin1String("reply_sent")) {
        emit replySent(ev.value("room_id").toString(), a->key);
    } else if (type == QLatin1String("member_joined")) {
        emit memberJoined(ev.value("room_id").toString(), ev.value("room_name").toString(),
                          ev.value("user_id").toString(), ev.value("name").toString(), a->key);
    } else if (type == QLatin1String("reply_failed")) {
        // its reason is in the core's own line
        qWarning().noquote() << "notification reply not sent: account" << a->key;
        emit replyFailed(ev.value("room_id").toString(), ev.value("message").toString(), ev.value("kept").toBool(), a->key);
    } else if (type == QLatin1String("verification_state")) {
        a->verificationState = ev.value("state").toString();
        if (shown)
            emit encryptionChanged();
    } else if (type == QLatin1String("recovery_state")) {
        a->recoveryState = ev.value("state").toString();
        if (shown)
            emit encryptionChanged();
    } else if (type == QLatin1String("draft")) {
        const QString key = draftKey(ev.value("room_id").toString(), ev.value("thread_root").toString());
        const QString text = ev.value("text").toString();
        if (text.isEmpty())
            a->drafts.remove(key);
        else
            a->drafts.insert(key, text);
    } else if (type == QLatin1String("verified_users")) {
        QSet<QString> users;
        for (const QVariant &u : ev.value("users").toList())
            users.insert(u.toString());
        if (users != a->verifiedUsers) {
            a->verifiedUsers = users;
            ++m_verifiedVersion;
            emit verifiedUsersChanged();
        }
    } else if (type == QLatin1String("profile")) {
        // a time zone shared in the profile follows the phone's (travel);
        // never set here by itself: the switch in Settings is the opt-in
        const QString tz = ev.value("time_zone").toString();
        if (!tz.isEmpty() && !systemTimeZone().isEmpty() && tz != systemTimeZone()) {
            qInfo() << "profile: the phone's time zone changed, the shared one follows";
            commandTo(a->key, { { "cmd", "set_time_zone" }, { "tz", systemTimeZone() } });
        }
        a->displayName = ev.value("display_name").toString();
        a->avatarPath = ev.value("avatar_path").toString();
        a->avatarVersion = ev.value("avatar_v").toLongLong();
        emit accountsChanged();
    } else if (type == QLatin1String("call_ring")) {
        // "Notifications on this phone" off: its calls do not ring either
        if (accountSilent(a)) {
            qInfo() << "call: ring for account" << a->key << "not shown, its notifications are off on this phone";
            return;
        }
        emit callRing(ev.value("room_id").toString(), ev.value("room_name").toString(),
                      ev.value("sender_name").toString(), ev.value("ring").toBool(),
                      ev.value("event_id").toString(), ev.value("expires_ms").toInt(), a->key);
    } else if (type == QLatin1String("rtc_pick")) {
        // the core's pick for "Direct Matrix call": the call it asked for, on the
        // account it was asked on, unless a call began meanwhile
        const QVariantMap d = m_directCall;
        if (d.value("account").toInt() != a->key || d.value("room_id") != ev.value("room_id")
                || m_voip->state() != QLatin1String("idle") || m_rtc->state() != QLatin1String("idle"))
            return;
        m_directCall.clear();
        const QString roomId = d.value("room_id").toString(), name = d.value("name").toString();
        qInfo().noquote() << "call: direct call" << (ev.value("native").toBool() ? "native" : "classic") << "by" << ev.value("why").toString();
        if (a != m_cur)
            return;
        if (ev.value("native").toBool())
            startNativeCall(roomId, name, ev.value("join").toBool());
        else
            placeCall(roomId, d.value("invitee").toString(), name, false);
        emit directCallPlaced();
    } else if (type == QLatin1String("rtc")) {
        // the native call's state, from the account it runs on
        if (a->key == m_rtcKey)
            m_rtc->handleEvent(ev);
    } else if (type == QLatin1String("voip") || type == QLatin1String("turn_server") || type == QLatin1String("voip_sent")) {
        // the call belongs to the account it rings or runs on; another
        // account's call meanwhile is not taken (its caller hears nothing)
        if (a->key != m_voipKey) {
            if (m_voip->state() != QLatin1String("idle")) {
                qInfo() << "voip: account" << a->key << "event while a call runs on" << m_voipKey << ", left";
                return;
            }
            m_voipKey = a->key;
            m_voip->setOwnUserId(a->userId);
        }
        if (type == QLatin1String("voip") && accountSilent(a)
                && ev.value("type").toString() == QLatin1String("m.call.invite")) {
            qInfo() << "voip: invite for account" << a->key << "not taken, its notifications are off on this phone";
            return;
        }
        if (type == QLatin1String("voip"))
            m_voip->handleEvent(ev);
        else if (type == QLatin1String("turn_server"))
            m_voip->handleTurn(ev);
        else
            m_voip->handleSent(ev);
    } else if (type == QLatin1String("pusher_checked")) {
        a->push->pusherChecked(ev.value("endpoint").toString(), ev.value("present").toBool());
    } else if (type == QLatin1String("pusher_set")) {
        a->push->pusherSet(ev.value("endpoint").toString());
    } else if (type == QLatin1String("push_notification")) {
        emit pushNotification(ev.value("room_id").toString(), ev.value("event_id").toString(), ev.value("room_name").toString(),
                              ev.value("sender_name").toString(),
                              PreviewKinds::shown(ev.value("body_kind").toString(), ev.value("body").toString()),
                              ev.value("is_dm").toBool(), ev.value("noisy").toBool(), a->key, ev.value("provisional").toBool());
    } else if (type == QLatin1String("push_retract")) {
        emit pushRetracted(ev.value("room_id").toString(), ev.value("event_id").toString(), a->key);
    }
}

Account *Rustrx::startAccount(int key, const QString &dir)
{
    QDir().mkpath(dir);
    Account *a = new Account;
    a->key = key;
    a->dir = dir;
    // the first account's keys stay where they always were
    a->lists = new RoomLists(&m_settings, key ? QStringLiteral("account%1/").arg(key) : QString(), this);
    RoomLists *lists = a->lists;
    // the shown account's lists speak for the app; every account's notify
    connect(lists, &RoomLists::settingsChanged, this, [this, a]() { if (a == m_cur) emit settingsChanged(); });
    connect(lists, &RoomLists::roomFilterChanged, this, [this, a]() { if (a == m_cur) emit roomFilterChanged(); });
    connect(lists, &RoomLists::spaceFilterChanged, this, [this, a]() { if (a == m_cur && !m_mergedView) emit roomFilterChanged(); });
    connect(lists, &RoomLists::tagFilterChanged, this, [this, a]() { if (a == m_cur && !m_mergedView) emit roomFilterChanged(); });
    connect(lists, &RoomLists::tagNamesChanged, this, [this, a]() { if (a == m_cur && !m_mergedView) emit roomFilterChanged(); });
    // hidden spaces and tags: the merged view takes them too
    connect(lists, &RoomLists::hiddenChanged, this, [this, a]() {
        if (a == m_cur)
            emit roomFilterChanged();
        refreshMerged(false);
    });
    connect(lists, &RoomLists::unreadChanged, this, [this, a]() {
        if (a == m_cur)
            emit unreadChanged();
        // accounts() shows the chats only: a new message in a room already
        // unread changes nothing there (every binding on it ran again)
        if (a->lists->unreadChats() != a->unreadChats) {
            a->unreadChats = a->lists->unreadChats();
            emit accountsChanged();
        }
    });
    connect(lists, &RoomLists::knockRequestsChanged, this, [this, a]() {
        if (a == m_cur)
            emit knockRequestsChanged();
        emit accountKnocksChanged(a->key);
        emit allKnockRequestsChanged();
    });
    connect(lists, &RoomLists::inboxChanged, this, [this, a]() {
        if (a == m_cur)
            emit inboxChanged();
        emit allInboxChanged();
        // accounts() marks an account with invitations: only when their
        // number changes, as with the unread chats
        if (a->lists->invitations() != a->invites) {
            a->invites = a->lists->invitations();
            emit accountsChanged();
        }
    });
    connect(lists, &RoomLists::newKnock, this,
            [this, a](const QString &roomId, const QString &roomName, bool isSpace, const QString &name, const QString &reason) {
        emit newKnock(roomId, roomName, isSpace, name, reason, a->key);
    });
    connect(lists, &RoomLists::newMessages, this, [this, a](const QString &roomId, const QString &roomName, int count, bool fresh) {
        emit newMessages(roomId, roomName, count, a->key, fresh);
    });
    connect(lists, &RoomLists::latestCame, this, [this, a](const QString &roomId) { emit latestCame(roomId, a->key); });
    // a message the homeserver pushed: its push should come (a dead push
    // channel, docs/PUSH.md)
    connect(lists, &RoomLists::pushExpected, this, [this, a]() {
        if (a->push && !m_handover.pushWake())
            a->push->notifyingSeen();
    });
    connect(lists, &RoomLists::roomRead, this, [this, a](const QString &roomId) { emit roomRead(roomId, a->key); });
    connect(lists, &RoomLists::invited, this,
            [this, a](const QString &roomId, const QString &roomName, const QString &inviter, bool direct, bool known) {
        // the account's Invitations switch off (.m.rule.invite_for_me): the
        // invitation is in the list, with no notification; unknown: one
        const QVariant rule = a->notificationRules.value(QStringLiteral("invites"));
        if (!rule.isValid() || rule.isNull() || rule.toBool())
            emit invited(roomId, roomName, inviter, direct, known, a->key);
    });
    connect(lists, &RoomLists::inviteGone, this, [this, a](const QString &roomId) { emit inviteGone(roomId, a->key); });
    // its own push registration, switched as the first account's is
    a->push = key ? new UnifiedPush(dir, this) : m_push;
    if (key)
        a->push->setEnabled(m_push->enabled());
    connect(a->push, &UnifiedPush::command, this, [this, a](const QVariantMap &cmd) { commandTo(a->key, cmd); });
    // a stand-in that covered for push (its registration dropped, then a
    // new one): not wanted once push works for every account, as at its start
    connect(a->push, &UnifiedPush::changed, this, &Rustrx::standInLeaveForPush);
    // push gone (unregistered, switched off): a paused sync must run again
    connect(a->push, &UnifiedPush::changed, this, [this, a]() {
        if (a->syncPaused && !pushPauseWanted(a))
            pushPauseResume(a, "push changed");
    });
    // counts only (read in another client, mostly): a paused sync runs
    // again so the read room's notification goes now, not at the next
    // message; pushPauseNow pauses it a minute later
    connect(a->push, &UnifiedPush::countsPushed, this, [this, a]() {
        if (a->syncPaused)
            pushPauseResume(a, "counts push");
    });
    // a push: the woken process fetches the message; a running app or
    // stand-in has it from its sync anyway
    connect(a->push, &UnifiedPush::pushed, this, [this, a](const QString &roomId, const QString &eventId) {
        emit pushed();
        // a paused sync runs again and brings the message as usual (its
        // notification included); pushPauseNow pauses it a minute later
        if (a->syncPaused)
            pushPauseResume(a, "push");
        if (!m_handover.pushWake())
            return;
        const QVariantMap cmd{ { "cmd", "push_handle" }, { "room_id", roomId }, { "event_id", eventId } };
        // the session may still be on its way: after it
        if (a->loggedIn)
            commandTo(a->key, cmd);
        else
            a->pendingPushes << cmd;
    });
    m_accounts << a;
    // the core's events name this account (eventCallback reads a->key)
    a->core = rustrx_start(dir.toUtf8().constData(), &Rustrx::eventCallback, a);
    if (a->core < 0)
        qWarning() << "rustrx_start failed for account" << key << ":" << a->core;
    return a;
}

Account *Rustrx::account(int key) const
{
    for (Account *a : m_accounts)
        if (a->key == key)
            return a;
    return nullptr;
}

QVariantList Rustrx::accounts() const
{
    QVariantList out;
    for (const Account *a : m_accounts) {
        // one with a login, or whose session the server ended (it asks again)
        if (!a->loggedIn && a->keptUser.isEmpty())
            continue;
        out << QVariantMap{
            { "key", a->key },
            { "user_id", a->loggedIn ? a->userId : a->keptUser },
            { "name", a->displayName },
            { "avatar", a->avatarPath },
            { "avatar_v", a->avatarVersion },
            { "logged_in", a->loggedIn },
            { "shown", a == m_cur },
            { "unread", a->lists->unreadChats() },
            { "invites", a->lists->invitations() },
        };
    }
    return out;
}

void Rustrx::placeCall(const QString &roomId, const QString &invitee, const QString &name, bool video)
{
    if (m_voip->state() == QLatin1String("idle")) {
        m_voipKey = m_cur->key;
        m_voip->setOwnUserId(m_cur->userId);
    }
    m_voip->place(roomId, invitee, name, video);
}

bool Rustrx::accountSilent(const Account *a) const
{
    PrivateStore *store = PrivateStore::instance();
    const QString list = store ? store->value(QStringLiteral("silentAccounts")).toString() : QString();
    return a && SilentAccounts::isSilent(list, a->userId);
}

void Rustrx::applySilence()
{
    for (Account *a : m_accounts)
        if (a->push && a->loggedIn)
            a->push->setSilenced(accountSilent(a));
}

void Rustrx::setPushEnabled(bool on)
{
    for (Account *a : m_accounts)
        a->push->setEnabled(on);
}

bool Rustrx::accountLoggedIn(int key) const
{
    const Account *a = account(key);
    return a && a->loggedIn;
}

int Rustrx::otherUnread() const
{
    int n = 0;
    for (const Account *a : m_accounts)
        if (a != m_cur && a->loggedIn)
            n += a->lists->unreadChats();
    return n;
}

QVariantMap Rustrx::roomInfoIn(int key, const QString &roomId) const
{
    const Account *a = account(key);
    return a ? a->lists->roomInfo(roomId) : QVariantMap();
}

bool Rustrx::switchAccount(int key)
{
    Account *a = account(key);
    if (!a)
        return false;
    if (a == m_cur)
        return true;
    // a call keeps its account in front: away from it only once it is
    // over; to it always (answering one that rings on another account)
    if (m_voip->state() != QLatin1String("idle") && key != m_voipKey) {
        qInfo() << "accounts: no switch away from a call's account";
        return false;
    }
    qInfo() << "accounts: showing" << key;
    closeThread();
    closeMedia();
    closeRoom();
    forgetPreviews();
    m_media->clearEmotes();
    m_timeline->clearEmotes();
    m_thread->clearEmotes();
    // the filter by space is the account's being left (another's spaces
    // next); the merged view's stays, a room opened there switches too
    m_cur->lists->setSpaceFilter(QString());
    m_cur->lists->setTagFilter(QString());
    m_cur = a;
    shownLists()->reloadSettings();
    m_settings.setValue(QLatin1String(Keys::kShownAccount), key);
    emitAllChanged();
    return true;
}

void Rustrx::addAccount()
{
    // an account without a login and nothing kept (logged out, or a login
    // given up) is used again
    for (Account *a : m_accounts)
        if (a->ready && !a->loggedIn && !a->loggingIn && a->keptUser.isEmpty() && !a->restoreFailed) {
            qInfo() << "accounts: a login for account" << a->key;
            emit showAccountRequested(a->key);
            return;
        }
    int key = 0;
    for (const Account *a : m_accounts)
        key = qMax(key, a->key);
    key++;
    qInfo() << "accounts: a login for the new account" << key;
    startAccount(key, m_dataDir + QLatin1String("/accounts/") + QString::number(key));
    emit showAccountRequested(key);
}

void Rustrx::browserLoginEnded(Account *a, bool raise)
{
    if (!a->browserLogin)
        return;
    a->browserLogin = false;
    if (!raise)
        return;
    // the browser came back to the loopback and stays in front: the app
    // comes back itself, logged in or with the login's error, as the login
    // page promises ("brings you back here"; 0.9.4 F2). Not in the stand-in
    // or a process woken for one push, which have no window
    if (m_handover.standIn() || m_handover.pushWake())
        return;
    qInfo() << "accounts: the browser login ended, account" << a->key << "to the front";
    emit activateRequested();
}

void Rustrx::requestShow(int key)
{
    if (m_handover.standIn() || m_handover.pushWake() || key == m_cur->key)
        return;
    emit showAccountRequested(key);
}

void Rustrx::emitAllChanged()
{
    emit shownAccountChanged();
    emit accountsChanged();
    emit stateChanged();
    emit encryptionChanged();
    emit syncStateChanged();
    emit roomsLoadedChanged();
    emit unreadChanged();
    emit knockRequestsChanged();
    emit inboxChanged();
    emit allInboxChanged();
    emit settingsChanged();
    emit roomFilterChanged();
    emit openRoomChanged();
}

void Rustrx::leaveIfNobodyLoggedIn()
{
    // the stand-in has nothing to do logged out. A session it could not
    // open yet (the store's key before the first unlock) is retried by its
    // unit after a failure exit; a real logout ends it for good
    if (!m_handover.standIn())
        return;
    bool retry = false;
    for (const Account *a : m_accounts) {
        if (!a->ready || a->loggedIn)
            return;
        retry = retry || a->restoreFailed;
    }
    qWarning() << "stand-in: no account logged in," << (retry ? "the unit tries again later" : "leaving");
    QTimer::singleShot(0, qApp, [retry]() { QCoreApplication::exit(retry ? 1 : 0); });
}
