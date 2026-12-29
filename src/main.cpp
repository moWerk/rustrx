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
#include <sailfishapp.h>
#include <QGuiApplication>
#include <QQuickView>
#include <QQmlContext>
#include <QScopedPointer>
#include <QStandardPaths>
#include <QtQml>
#include <QDateTime>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include "EngineBridge.h"
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>
#include <QTimer>

#include <malloc.h>

#include "BusLeave.h"
#include "GstGuard.h"
#include "Handover.h"
#include "InstallCheck.h"
#include "LocalOnly.h"
#include "NameProof.h"
#include "NotifyGate.h"
#include "QuitSignals.h"
#include "ReplyWait.h"
#include "Rustrx.h"
#include "UnifiedPush.h"
#include "Voip.h"
#include "NativeCall.h"
#include "DebugLog.h"
#include "FrameStats.h"
#include "Perf.h"
#include "AvatarProvider.h"
#include "BlurProvider.h"
#include "CallTone.h"
#include "ComposerKeys.h"
#include "KeyboardSlide.h"
#include "Twemoji.h"
#include "PrivateSettings.h"
#include "AppLock.h"
#include "DconfOld.h"
#include <QSettings>
#include "RoomModel.h"
#include "TimelineModel.h"
#include "VoiceRecorder.h"
#include "Keys.h"
#include "rustrx_core.h"

static const QString kService = QString::fromLatin1(Keys::kBusName);

// the earlier process leaves (the stand-in after a handover, the app after a
// close in background mode): its store is free once its bus name is gone
static bool waitForNameToGo(QDBusConnection &bus)
{
    QElapsedTimer t;
    t.start();
    while (bus.interface()->isServiceRegistered(kService)) {
        if (t.elapsed() > Keys::kNameGoneTimeoutMs)
            return false;
        QThread::msleep(Keys::kNameGonePollMs);
    }
    return true;
}

// Another program holds Rustrx's bus name (audit 0.8.4 IPC6): Rustrx
// cannot start. A push-woken process says so in one notification per boot
// (the author's choice), then leaves.
static void nameTaken(const QString &dataDir)
{
    qWarning() << "startup: the bus name is held by a program that is not Rustrx";
    if (!NameProof::firstThisBoot(dataDir + QLatin1Char('/') + QLatin1String(Keys::kNameTakenFile)))
        return;
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl::fromLocalFile(SailfishApp::pathTo(QStringLiteral("qml/NameTakenNote.qml")).toLocalFile()));
    QScopedPointer<QObject> note(component.create());
    if (!note) {
        qWarning() << "NameTakenNote.qml:" << component.errors();
        return;
    }
    QMetaObject::invokeMethod(note.data(), "publish");
    // the call on its way before the process ends
    QEventLoop wait;
    QTimer::singleShot(Keys::kNameTakenNoteMs, &wait, &QEventLoop::quit);
    wait.exec();
}

int main(int argc, char *argv[])
{
    Perf::clock().start();
    // before any thread: few malloc arenas (Keys.h)
    mallopt(M_ARENA_MAX, Keys::kMallocArenas);
    // no playlist demuxers, for whatever starts GStreamer (audit UC4)
    GstGuard::setEnvironment();
    // Qt Multimedia's resource set keeps its class "player" (0.9.5.1;
    // Service.qml, docs/CALLS.md, "The earpiece")

    // the stand-in: started by the user unit, with the session or when the
    // app is closed in background mode. It never has a window and does not
    // even connect to the display: the home screen counts any connected
    // process as the running app, and a launcher tap then waits for its
    // window (a spinning tile).
    const bool standIn = qgetenv(Keys::kEnvBackground) == "1";
    // started by the push distributor through D-Bus activation of the
    // connector name, for one push: no window either, and gone soon after
    const bool pushWake = qgetenv(Keys::kEnvPushWake) == "1";
    if (standIn || pushWake)
        qputenv("QT_QPA_PLATFORM", "minimal");
    // Mesa's shader cache: in the sandbox ~/.cache is a fresh tmpfs, so it
    // was empty at every start and the first frame compiled every shader
    // again (520-610 ms on the Prawn's render thread, 222-289 ms with this).
    // The app's own cache folder (CacheLocation) is kept; before the
    // display is opened, and only where nobody chose one. hybris ignores it.
    else if (qEnvironmentVariableIsEmpty("MESA_SHADER_CACHE_DIR")) {
        const QByteArray xdg = qgetenv("XDG_CACHE_HOME");
        const QString cache = (xdg.isEmpty() ? QDir::homePath() + QLatin1String("/.cache") : QString::fromLocal8Bit(xdg))
                + QLatin1String("/net.mowerk/harbour-rustrx/mesa-shaders");
        if (QDir().mkpath(cache))
            qputenv("MESA_SHADER_CACHE_DIR", QFile::encodeName(cache));
    }

    QScopedPointer<QGuiApplication> app(SailfishApp::application(argc, argv));
    app->setOrganizationName(QStringLiteral("net.mowerk"));
    app->setApplicationName(QStringLiteral("harbour-rustrx"));
    // the debug log (Settings): the app and the stand-in each their own file
    DebugLog::install(QLatin1String(standIn ? Keys::kLogBackground : pushWake ? Keys::kLogPush : Keys::kLogApp));
    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    // the install as this process found it: an update under it is seen
    // (InstallCheck.h), and no page of the update meets this core
    InstallWatch install({ SailfishApp::pathTo(QStringLiteral("lib")).toLocalFile(),
                           SailfishApp::pathTo(QStringLiteral("translations")).toLocalFile() },
                         SailfishApp::pathTo(QStringLiteral("qml")).toLocalFile(),
                         QUrl(QStringLiteral("qrc:/rustrx/OutdatedPage.qml")));
    // the core reads the same variable for its own perf: lines
    if (qgetenv(Keys::kEnvPerf) == "1" || QFile::exists(dataDir + QLatin1Char('/') + QLatin1String(Keys::kPerfFlag))) {
        QLoggingCategory::setFilterRules(QStringLiteral("rustrx.perf.debug=true"));
        qputenv(Keys::kEnvPerf, "1");
    }
    Perf::mark("main", 0);
    Perf::mark("app");
    // restricted mode (Settings > Privacy) as the private file has it, or
    // its first value as written below: no debug log in it
    const bool restricted = QSettings(Rustrx::settingsFile(), QSettings::IniFormat)
            .value(QStringLiteral("settings/restrictedMode"),
                   Handover::sessionOnDisk(dataDir) ? false : Keys::kRestrictedModeDefault).toBool();
    DebugLog::setEnabled(!restricted && QSettings(Rustrx::settingsFile(), QSettings::IniFormat).value(QLatin1String(Keys::kDebugLog), Keys::kDebugLogDefault).toBool());
    // perf: twemoji when its names are in (a worker thread; after the log is set up)
    Twemoji::start(SailfishApp::pathTo(QStringLiteral("qml/twemoji")).toLocalFile());

    qmlRegisterUncreatableType<RoomModel>("Rustrx", 1, 0, "RoomModel", "owned by rustrx");
    qmlRegisterUncreatableType<TimelineModel>("Rustrx", 1, 0, "TimelineModel", "owned by rustrx");
    qmlRegisterUncreatableType<UnifiedPush>("Rustrx", 1, 0, "UnifiedPush", "owned by rustrx");
    qmlRegisterUncreatableType<Voip>("Rustrx", 1, 0, "Voip", "owned by rustrx");
    qmlRegisterUncreatableType<NativeCall>("Rustrx", 1, 0, "NativeCall", "owned by rustrx");
    qmlRegisterUncreatableType<CallRoute>("Rustrx", 1, 0, "CallRoute", "owned by rustrx");
    qmlRegisterUncreatableType<Presence>("Rustrx", 1, 0, "Presence", "owned by rustrx");
    // the settings other apps must not reach (components/Settings.qml)
    qmlRegisterType<PrivateSettings>("Rustrx", 1, 0, "PrivateSettings");
    qmlRegisterType<AppLock>("Rustrx", 1, 0, "AppLock");
    qmlRegisterType<ComposerKeys>("Rustrx", 1, 0, "ComposerKeys");
    qmlRegisterType<CallTone>("Rustrx", 1, 0, "CallTone");
    // the tuned numbers (import Rustrx 1.0): one registration serves the
    // window's engine and Service.qml's
    qmlRegisterSingletonType(QUrl::fromLocalFile(SailfishApp::pathTo(QStringLiteral("qml/singletons/Tunables.qml")).toLocalFile()),
                             "Rustrx", 1, 0, "Tunables");

    // the stand-in is the fallback: not wanted while push works. Wanted
    // when chosen, and while the distributor has dropped push's
    // registration (push stays chosen; set by a process woken for it)
    if (standIn && ((!QFile::exists(Rustrx::backgroundFlagPath()) && !UnifiedPush::droppedOnDisk(dataDir))
                    || UnifiedPush::activeOnDisk(dataDir)))
        return 0;
    // nor logged out: it took the name for a moment, and a launcher tap in
    // that moment reached a process on its way out (the Prawn, 2026-11-25)
    if (standIn && !Handover::sessionOnDisk(dataDir)) {
        qInfo() << "stand-in: no account logged in, not started";
        return 0;
    }
    if (pushWake) {
        // push switched off, or someone (the app, the stand-in) has the
        // connector name already and takes the push itself
        if (!UnifiedPush::enabledOnDisk(dataDir))
            return 0;
        if (QDBusConnection::sessionBus().interface()->isServiceRegistered(QString::fromLatin1(UnifiedPush::kConnectorName)))
            return 0;
    }

    // One process at a time, and the bus name is the lock (taken before
    // the store is opened): a second launch asks the running one to show its
    // window and leaves, unless that one is the stand-in, which leaves
    // instead. The stand-in never pushes anyone out: whoever holds the name
    // (the app, mostly) has the account already, so it leaves at once.
    QDBusConnection bus = QDBusConnection::sessionBus();
    const QString secretPath = dataDir + QLatin1Char('/') + QLatin1String(NotifyGate::kSecretFile);
    if (!bus.registerService(kService)) {
        // a woken process does not wait for anyone: the running one has the
        // push. Unless the name's holder cannot prove it is a Rustrx (IPC6):
        // then nothing of Rustrx can start, and that is said once per boot
        if (pushWake) {
            if (NameProof::holderOf(bus, kService, NotifyGate::secret(secretPath), Keys::kProofWaitMs) == NameProof::Holder::Other)
                nameTaken(dataDir);
            return 0;
        }
        // a stand-in started while the app runs (the unit restarted, the
        // session's start): not needed, which is no failure (exit 0; the
        // unit restarts on failure only). A closing app lets go of the name
        // before it asks for the stand-in (aboutToQuit, then the request).
        if (standIn) {
            qInfo() << "stand-in: Rustrx is running already, not started";
            return 0;
        }
        bool takeOver = false;
        {
            // the stand-in leaves only for proof of the data folder's secret
            // (IPC1 d), bound to its own unique name: the secret itself never
            // goes to whoever holds the name
            QDBusMessage call = QDBusMessage::createMethodCall(kService, QString::fromLatin1(Keys::kObjectPath),
                    QString::fromLatin1(Keys::kInterface), QStringLiteral("activateWith"));
            call << NameProof::leaveToken(NotifyGate::secret(secretPath), bus.interface()->serviceOwner(kService).value());
            QDBusMessage plain = QDBusMessage::createMethodCall(kService, QString::fromLatin1(Keys::kObjectPath),
                    QString::fromLatin1(Keys::kInterface), QStringLiteral("activate"));
            // gone in the meantime: the name is free for this one (a call
            // that may start a process would start a third Rustrx)
            call.setAutoStartService(false);
            plain.setAutoStartService(false);
            // one that is still starting (it waits for sailfish-secrets,
            // say) has the name but not its object yet: asked again
            QElapsedTimer asked;
            asked.start();
            QDBusMessage reply;
            for (;;) {
                reply = bus.call(call, QDBus::Block, Keys::kActivateTimeoutMs);
                // a Rustrx from before 0.8.4 (a stand-in still running after
                // the update) knows only activate
                if (reply.errorName() == QLatin1String("org.freedesktop.DBus.Error.UnknownMethod")) {
                    const QDBusMessage old = bus.call(plain, QDBus::Block, Keys::kActivateTimeoutMs);
                    if (old.type() == QDBusMessage::ReplyMessage)
                        reply = old;
                }
                const QString error = reply.errorName();
                const bool starting = error == QLatin1String("org.freedesktop.DBus.Error.UnknownObject")
                        || error == QLatin1String("org.freedesktop.DBus.Error.UnknownMethod")
                        || error == QLatin1String("org.freedesktop.DBus.Error.UnknownInterface");
                if (!starting || asked.elapsed() > Keys::kActivateRetryMs)
                    break;
                QThread::msleep(Keys::kNameGonePollMs);
            }
            // no answer: the stand-in was leaving already
            takeOver = reply.type() == QDBusMessage::ErrorMessage
                    || (!reply.arguments().isEmpty() && reply.arguments().first().toBool());
        }
        if (!takeOver)
            return 0;
        if (!waitForNameToGo(bus) || !bus.registerService(kService)) {
            qWarning() << "startup: the running Rustrx did not make way within"
                       << Keys::kNameGoneTimeoutMs << "ms; not started";
            return 1;
        }
    }

    Perf::mark("bus");
    // from the moment the name is held, the proof that it is ours (IPC2, IPC6)
    NameProof::Responder proof(secretPath, { kService, QString::fromLatin1(UnifiedPush::kConnectorName) });
    if (!bus.registerObject(QString::fromLatin1(Keys::kProofPath), &proof, QDBusConnection::ExportScriptableSlots))
        qWarning() << "startup: the name proof could not be exported";
    // from here a SIGTERM (the unit stopped, the session's end), SIGINT or
    // SIGHUP waits for the event loop and its normal quit below
    QuitSignals::install();
    // the private settings, for both engines: by the one process that holds
    // the name (whichever runs first after the update moves them out of dconf)
    PrivateStore privateSettings(Rustrx::settingsFile());
    {
        DconfOld dconf;
        privateSettings.migrate(dconf);
    }
    // restricted mode's first value, once: off where a login is on the
    // phone already (an install from before 0.9.7), else the default; so a
    // later change of the default never switches an existing install
    privateSettings.setOnce(QStringLiteral("restrictedMode"), restricted);
    // ~/.local/share/harbour-rustrx/harbour-rustrx: session, store, media
    Rustrx rustrx(dataDir);
    Perf::mark("rustrx");
    // at the end the core stops first, then the name (the store's lock)
    // goes, so the next Rustrx never opens a store this one still writes
    const bool windowless = standIn || pushWake;
    QObject::connect(app.data(), &QCoreApplication::aboutToQuit, [&bus, &rustrx, windowless]() {
        // a call is hung up first, while the core can still send
        rustrx.voip()->endForQuit(Keys::kVoipQuitHangupMs);
        rustrx_shutdown(Keys::kShutdownMs);
        if (!windowless) {
            bus.unregisterService(kService);
            return;
        }
        // what was asked meanwhile is handed over to the app, not lost
        rustrx.setLeaving();
        BusLeave::releaseName(bus, kService, rustrx.busObjects());
    });
    // as the Quit button does: the stand-in's line closed, then the order above
    QuitSignals::watch(app.data(), [&rustrx](int sig) {
        qInfo() << "quit: signal" << sig << "received, quitting";
        rustrx.quitForSignal();
    });
    rustrx.setStandIn(standIn);
    rustrx.setPushWake(pushWake);
    UnifiedPush::setWoken(pushWake);
    // the connector (pushes reach whichever Rustrx process runs)
    rustrx.firstPush()->exportConnector();
    // the app's alone: a process woken for a push in the moment between a
    // handover and the app's start would take the file and lose it (an
    // answered call among it)
    if (!windowless)
        rustrx.takeHandover();
    Perf::mark("connector");
    // before the window, so it outlives the QML that uses it
    VoiceRecorder voice;

    // notifications and the wake job, for the life of the process
    QQmlEngine serviceEngine;
    LocalOnly localOnly;
    serviceEngine.setNetworkAccessManagerFactory(&localOnly);
    serviceEngine.rootContext()->setContextProperty(QStringLiteral("rustrx"), &rustrx);
    QQmlComponent serviceComponent(&serviceEngine, QUrl::fromLocalFile(
            SailfishApp::pathTo(QStringLiteral("qml/Service.qml")).toLocalFile()));
    QScopedPointer<QObject> service(serviceComponent.create());
    if (!service)
        qWarning() << "Service.qml:" << serviceComponent.errors();
    Perf::mark("service");
    // the notifications an earlier process left: a blocking call to the home
    // screen, which is busy with the launch. The window-less processes take
    // them now, the app after its first frame (or at its first notification)
    if (service && (standIn || pushWake))
        QMetaObject::invokeMethod(service.data(), "takeOverOld");

    if (pushWake) {
        // gone 30 s after the last push, after 2 minutes at the most (a
        // reply it took holds the end until its answer, ReplyWait); a
        // call ringing here (a pushed invite) holds both until its ring
        // ends, then the 30 s for its missed call, Decline or Answer
        QTimer idle;
        idle.setSingleShot(true);
        idle.setInterval(Keys::kPushIdleMs);
        Voip *voip = rustrx.voip();
        const auto ringing = [voip]() { return voip->state() == QLatin1String("incoming"); };
        const auto kick = [&idle, ringing]() { if (!ringing()) idle.start(); };
        QObject::connect(&rustrx, &Rustrx::pushed, &idle, kick);
        // woken by a notification's button instead: as long again for it
        QObject::connect(&rustrx, &Rustrx::markReadRequested, &idle, kick);
        QObject::connect(&rustrx, &Rustrx::replyRequested, &idle, kick);
        QObject::connect(&rustrx, &Rustrx::reactRequested, &idle, kick);
        // a reply's outcome, so its "not sent" notification is still posted
        QObject::connect(&rustrx, &Rustrx::replySent, &idle, kick);
        QObject::connect(&rustrx, &Rustrx::replyFailed, &idle, kick);
        // a reply taken here keeps the process until its answer
        // (Rustrx::leaveWithin, ReplyWait): a quit before it lost the
        // reply without a word
        const auto leave = [&rustrx, &service, ringing]() {
            // a ring's end starts the idle wait again
            if (ringing())
                return;
            // a quiet line whose text has not come gets its alert now
            // (Service.qml alertProvisional, 0.9.4 B5)
            if (service)
                QMetaObject::invokeMethod(service.data(), "alertProvisional");
            rustrx.leaveWithin(ReplyWait::kHoldMs);
        };
        QObject::connect(&idle, &QTimer::timeout, app.data(), leave);
        idle.start();
        QTimer maxLife;
        maxLife.setSingleShot(true);
        bool overdue = false;
        QObject::connect(&maxLife, &QTimer::timeout, app.data(), [&overdue, ringing, leave]() {
            if (ringing())
                overdue = true;
            else
                leave();
        });
        bool rang = false;
        QObject::connect(voip, &Voip::changed, &idle, [&]() {
            if (ringing() == rang)
                return;
            rang = ringing();
            if (rang) {
                idle.stop();
                return;
            }
            idle.start();
            if (overdue)
                maxLife.start(Keys::kPushIdleMs);
        });
        maxLife.start(Keys::kPushMaxLifeMs);
        const int rc = app->exec();
        // woken by the distributor's Unregistered (or still without a new
        // registration): nothing would cover a closed Rustrx, so the stand-in
        if (!QuitSignals::received() && UnifiedPush::droppedOnDisk(dataDir) && !UnifiedPush::activeOnDisk(dataDir)
                && Handover::sessionOnDisk(dataDir)) {
            qInfo() << "push: registration dropped, asking for the stand-in";
            Rustrx::request(Keys::kStandInRequest);
        }
        return rc;
    }
    if (standIn) {
        // an update installed under it: it ends, as a failure, and its unit
        // starts the new one a minute later (Restart=on-failure). The
        // package's %post restarts it at once where it reaches the session
        bool forUpdate = false;
        QObject::connect(&install, &InstallWatch::installChanged, &rustrx, [&rustrx, &forUpdate]() {
            qInfo() << "stand-in: Rustrx was updated, quitting for the new one";
            forUpdate = true;
            rustrx.quit();
        });
        install.watch(Keys::kInstallSettleMs);
        const int rc = app->exec();
        return forUpdate && !QuitSignals::received() ? Keys::kExitUpdated : rc;
    }

    // made before the window, so it outlives the window that reads it
    KeyboardSlide keyboardSlide;
    // the window's calls into Service, copied across the two engines
    // (EngineBridge.h: the quit-time crash of 0.9.1)
    EngineBridge serviceBridge(service.data());
    // the window lives as long as the process (see Service.qml)
    QScopedPointer<QQuickView> view(SailfishApp::createView());
    Perf::mark("view");
    // the first frame, the main page's with a saved session, else StartPage's
    // (render thread, so direct and once)
    static QAtomicInt framed;
    QObject *serviceObject = service.data();
    QObject::connect(view.data(), &QQuickWindow::frameSwapped, view.data(), [serviceObject]() {
        if (!framed.load() && framed.testAndSetRelaxed(0, 1)) {
            Perf::mark("frame");
            if (serviceObject)
                QMetaObject::invokeMethod(serviceObject, "takeOverOld", Qt::QueuedConnection);
        }
    }, Qt::DirectConnection);
    view->engine()->setNetworkAccessManagerFactory(&localOnly);
    view->rootContext()->setContextProperty(QStringLiteral("rustrx"), &rustrx);
    view->rootContext()->setContextProperty(QStringLiteral("voice"), &voice);
    view->rootContext()->setContextProperty(QStringLiteral("keyboardSlide"), &keyboardSlide);
    view->rootContext()->setContextProperty(QStringLiteral("service"), service.data());
    view->rootContext()->setContextProperty(QStringLiteral("serviceBridge"), &serviceBridge);
    view->rootContext()->setContextProperty(QStringLiteral("appVersion"), QStringLiteral(APP_VERSION));
    view->engine()->addImageProvider(QStringLiteral("rxavatar"), new AvatarProvider);
    view->engine()->addImageProvider(QStringLiteral("rxblur"), new BlurProvider);
    // an update installed under the open app: the window says so
    // (rustrx.outdated) and loads no page of it (InstallCheck.h); looked
    // at when the folders change and whenever the app comes to the front
    install.setLookInterval(Keys::kInstallCheckMs);
    view->engine()->setUrlInterceptor(&install);
    QObject::connect(&install, &InstallWatch::installChanged, &rustrx, &Rustrx::setOutdated);
    QObject::connect(app.data(), &QGuiApplication::applicationStateChanged, &rustrx, [&install, &rustrx](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive && install.changed())
            rustrx.setOutdated();
    });
    install.watch(Keys::kInstallSettleMs);
    view->setSource(SailfishApp::pathToMainQml());
    Perf::mark("qml");
    // frame timing in the log, for comparing builds: RUSTRX_FRAMES=1
    if (qgetenv("RUSTRX_FRAMES") == "1")
        new FrameStats(view.data());
    QObject::connect(&rustrx, &Rustrx::activateRequested, view.data(), [&view, &rustrx]() {
        // closed and only waiting for a reply's answer: the window is not
        // made again (lipstick crashed on a window taken down and made
        // later); a launch after the process is gone opens the app
        if (rustrx.quitting()) {
            qInfo() << "quit: asked for the window while leaving, not shown";
            return;
        }
        view->showFullScreen();
        view->raise();
        view->requestActivate();
    });
    QObject::connect(&rustrx, &Rustrx::closeRequested, view.data(), &QWindow::close);
    // the window closed: the process ends through Rustrx's quit, which
    // first waits (headless) for a notification reply still on its way
    app->setQuitOnLastWindowClosed(false);
    QObject::connect(app.data(), &QGuiApplication::lastWindowClosed, &rustrx, &Rustrx::quitForWindowClosed);
    view->show();
    Perf::mark("show");
    const int rc = app->exec();
    // closed in background mode: the stand-in takes over (it waits for this
    // process to be gone); not when a signal ended it (the session's end)
    if (!QuitSignals::received() && (rustrx.background() || UnifiedPush::droppedOnDisk(dataDir))
            && !UnifiedPush::activeOnDisk(dataDir) && Handover::sessionOnDisk(dataDir))
        Rustrx::request(Keys::kStandInRequest);
    return rc;
}
