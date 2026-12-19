# Rustrx: a Matrix client for Sailfish OS. The Matrix side is librustrx
# (core/, Rust, matrix-rust-sdk), built separately and shipped in
# /usr/share/harbour-rustrx/lib; this project is the Silica UI around it.
TARGET = harbour-rustrx

isEmpty(VERSION): VERSION = 0.4.3
DEFINES += APP_VERSION=\\\"$$VERSION\\\"

QT += dbus multimedia network
# the call page over the lock screen: a window's CATEGORY for lipstick
# (QPlatformNativeInterface::setWindowProperty, Rustrx::showOverLock)
QT += gui-private
# calls: GStreamer's webrtcbin (Voip.cpp)
CONFIG += link_pkgconfig
PKGCONFIG += gstreamer-1.0 gstreamer-sdp-1.0 gstreamer-webrtc-1.0 gstreamer-app-1.0 gstreamer-video-1.0 speexdsp
# where a call is heard (CallRoute.cpp)
PKGCONFIG += libpulse
# the old dconf settings, read once (DconfOld.h)
PKGCONFIG += mlite5

CONFIG += sailfishapp sailfishapp_i18n sailfishapp_i18n_idbased sailfishapp_i18n_unfinished

SOURCES += src/main.cpp \
    src/Rustrx.cpp \
    src/Handover.cpp \
    src/Media.cpp \
    src/ShareAdaptor.cpp \
    src/RoomLists.cpp \
    src/RoomModel.cpp \
    src/TimelineModel.cpp \
    src/Twemoji.cpp \
    src/UnifiedPush.cpp \
    src/VoiceRecorder.cpp \
    src/DebugLog.cpp \
    src/FrameStats.cpp \
    src/KeyboardSlide.cpp \
    src/CallState.cpp \
    src/OtherPlayers.cpp \
    src/Voip.cpp \
    src/VideoFrames.cpp \
    src/CallRoute.cpp \
    src/CallTone.cpp \
    src/PrivateSettings.cpp \
    src/AppLock.cpp

HEADERS += src/Rustrx.h \
    src/AccountDirs.h \
    src/BusLeave.h \
    src/QuitSignals.h \
    src/ReplyWait.h \
    src/Handover.h \
    src/Media.h \
    src/EmojiPicture.h \
    src/Keys.h \
    src/ShareAdaptor.h \
    src/RoomLists.h \
    src/PreviewKinds.h \
    src/RoomModel.h \
    src/RoleTable.h \
    src/TimelineModel.h \
    src/Twemoji.h \
    src/UnifiedPush.h \
    src/VoiceRecorder.h \
    src/DebugLog.h \
    src/LogAnonymiser.h \
    src/FrameStats.h \
    src/ComposerKeys.h \
    src/KeyboardSlide.h \
    src/EngineBridge.h \
    src/CallState.h \
    src/OtherPlayers.h \
    src/Voip.h \
    src/NativeCall.h \
    src/VideoFrames.h \
    src/AecFrames.h \
    src/CallKeepAlive.h \
    src/CallRoute.h \
    src/CallTone.h \
    src/CallRoutePlan.h \
    src/LocalOnly.h \
    src/Exif.h \
    src/Mp4.h \
    src/OutgoingGate.h \
    src/Png.h \
    src/Wipe.h \
    src/CoreEvent.h \
    src/DevHook.h \
    src/MemProbe.h \
    src/Perf.h \
    src/RoundAvatar.h \
    src/AvatarProvider.h \
    src/Blurhash.h \
    src/BlurProvider.h \
    src/ShareCopy.h \
    src/ShareJob.h \
    src/SaveFolder.h \
    src/NewMedia.h \
    src/PushPause.h \
    src/PrivateSettings.h \
    src/AppLock.h \
    src/DconfOld.h \
    src/StoreKeyGuard.h \
    src/NameProof.h \
    src/Presence.h \
    src/ClockFormat.h \
    src/SilentAccounts.h \
    src/InstallCheck.h \
    src/rustrx_core.h

# the page shown in place of pages from an update installed under the
# running process (InstallCheck.h): built in, so it is the process's own
RESOURCES += src/outdated.qrc

# the prebuilt core: lib/librustrx.so at build time, next to the data at run time
LIBS += -L$$PWD/lib -lrustrx
QMAKE_LFLAGS += -Wl,-rpath,/usr/share/$${TARGET}/lib
corelib.files = lib/librustrx.so
corelib.path = /usr/share/$${TARGET}/lib
INSTALLS += corelib

# notifications open their room through this service, also when the app is closed
# and a push (UnifiedPush) wakes it through its connector name, without a window
# Rustrx's call streams as calls for Sailfish's audio policy (CallRoute.h)
# the sandbox's own lines for this app, which sailjail adds by its name:
# the app lock's calls to the device lock service (src/AppLock.h)
sailjailprofile.files = rpm/harbour-rustrx.profile
sailjailprofile.path = /etc/sailjail/permissions
INSTALLS += sailjailprofile

xpolicy.files = rpm/harbour-rustrx-xpolicy.conf
xpolicy.path = /etc/pulse/xpolicy.conf.d
INSTALLS += xpolicy

dbusservice.files = dbus/net.mowerk.harbour_rustrx.service dbus/org.unifiedpush.Connector.rustrx.service
dbusservice.path = /usr/share/dbus-1/services
INSTALLS += dbusservice

# notification categories: a message vibrates, a call rings
categories.files = notificationcategories/x-harbour-rustrx.message.conf notificationcategories/x-harbour-rustrx.call.conf notificationcategories/x-harbour-rustrx.missed.conf notificationcategories/x-harbour-rustrx.silenced.conf notificationcategories/x-harbour-rustrx.ringtone.conf notificationcategories/x-harbour-rustrx.messagetone.conf
categories.path = /usr/share/lipstick/notificationcategories
INSTALLS += categories

# background mode: started with the session when the user switched it on;
# the path units start the stand-in and the app when the sandbox asks
autostart.files = systemd/harbour-rustrx.service systemd/harbour-rustrx-open.service \
    systemd/harbour-rustrx-standin.path systemd/harbour-rustrx-open.path
autostart.path = /usr/lib/systemd/user
INSTALLS += autostart

# secrets/secrets.pro (built by the spec): the sailfish-secrets plugin
DISTFILES += qml/harbour-rustrx.qml \
    qml/Service.qml \
    qml/NameTakenNote.qml \
    qml/call-bridge.js \
    qml/pages/*.qml \
    qml/pages/settings/*.qml \
    qml/components/*.qml \
    qml/cover/*.qml \
    qml/singletons/*.qml \
    qml/sounds/*.wav \
    rpm/harbour-rustrx.spec \
    harbour-rustrx.desktop

SAILFISHAPP_ICONS = 86x86 108x108 128x128 172x172

# qsTrId() with //% engineering English: the id based build keeps the
# unfinished entries, so the default .qm carries that English.
TRANSLATIONS += translations/harbour-rustrx.ts \
    translations/harbour-rustrx-de.ts
