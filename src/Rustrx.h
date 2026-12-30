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
#ifndef RUSTRX_H
#define RUSTRX_H

#include "Handover.h"
#include "NotifyGate.h"
#include "PixelGate.h"
#include "ReplyWait.h"
#include "CallRoute.h"
#include "Presence.h"
#include "RoomLists.h"

#include <MDConfItem>
#include <QDBusContext>
#include <QElapsedTimer>
#include <QHash>
#include <QMetaMethod>
#include <QObject>
#include <QSet>
#include <QSettings>
#include <QVariantList>
#include <QVariantMap>

class Media;
class RoomModel;
class TimelineModel;
class UnifiedPush;
class Voip;
class NativeCall;
class CallState;
class OtherPlayers;
class QTimer;

// One account: its core (librustrx's number for it), its folder and the
// state its events bring. Every account's core runs; the app shows one.
struct Account {
    // rustrx_start's number for its core
    int core = -1;
    // its folder, and its name for the notifications and the settings:
    // 0 the data folder itself, n its accounts/n
    int key = 0;
    QString dir;
    // the tabs' room lists, unread totals, requests to join
    RoomLists *lists = nullptr;
    // the core's last `rooms`, for the merged view
    QVariantList lastRooms;
    // the chats with something unread that accounts() last showed
    int unreadChats = 0;
    // and the invitations it last showed (its dot there, 0.9.4 D19)
    int invites = 0;
    // its push registration (UnifiedPush), in its own folder
    UnifiedPush *push = nullptr;
    // pushes that came before its session was back (the woken process)
    QList<QVariantMap> pendingPushes;
    bool ready = false;
    bool loggedIn = false;
    bool loggingIn = false;
    // that login runs in the browser (single sign-on, the account service's
    // page, a sign-up there): its end brings the app back to the front,
    // where the browser stays on the loopback page (0.9.4 F2)
    bool browserLogin = false;
    // logged in from the login page in this run (not a restored session)
    bool newLogin = false;
    // the classic /sync, not sliding sync (logged_in's sliding_sync)
    bool classicSync = false;
    // what the server offers for QR linking (server_features)
    bool deviceLogin = false;
    bool qrRendezvous = false;
    // the server's master rule is on: it notifies of nothing (another
    // client's "notifications for this account" off; account_notifications)
    bool notificationsOff = false;
    // the rest of account_notifications as it came (dm, group, room_mention,
    // invites, calls, keywords); empty until the first one
    QVariantMap notificationRules;
    bool restoreFailed = false;
    bool restoring = false;
    // no room list of this login yet
    bool firstRooms = true;
    QString userId;
    QString homeserver;
    QString syncState = QStringLiteral("idle");
    // its sync paused while the app is out of front and push brings the
    // messages (sync_paused), since when (wall time, for the safety check)
    bool syncPaused = false;
    qint64 pausedAtMs = 0;
    QString logoutReason;
    QString keptUser;
    // logged out here (not a session the server ended): its notifications
    // went with it, and a late tap on one must not show its empty slot
    bool signedOff = false;
    QString verificationState = QStringLiteral("unknown");
    QString recoveryState = QStringLiteral("unknown");
    QString storeState;
    // the own name and picture (the account button and list)
    QString displayName;
    QString avatarPath;
    qint64 avatarVersion = 0;
    // the people of its direct chats we verified (verified_users)
    QSet<QString> verifiedUsers;
    // unsent text per room, as the store has it
    QHash<QString, QString> drafts;
};

// The bridge to librustrx: commands go out as JSON, events come back on
// tokio threads and are re-posted onto the GUI thread before anything here
// changes. One instance per process, exposed to QML as `rustrx`.
class Rustrx : public QObject, protected QDBusContext
{
    Q_OBJECT
    // Keys::kInterface; Q_CLASSINFO takes a literal only
    Q_CLASSINFO("D-Bus Interface", "net.mowerk.harbour_rustrx")
    Q_PROPERTY(bool ready READ ready NOTIFY stateChanged)
    // the dev-commands file is in the data folder (as for dev()): only then
    // do the debug dconf keys that act do anything (components/DebugValue);
    // dconf is not private to Rustrx. Looked at again when the app
    // comes to the front
    Q_PROPERTY(bool devMode READ devMode NOTIFY devModeChanged)
    // the shown account had a saved session when the app started: the main
    // page is the first page, before the core has restored it
    Q_PROPERTY(bool sessionSaved READ sessionSaved CONSTANT)
    // the first room list of this login has arrived (empty or not)
    Q_PROPERTY(bool roomsLoaded READ roomsLoaded NOTIFY roomsLoadedChanged)
    // emoji as Twemoji pictures (Settings > App "Twemoji"); off, the
    // phone's emoji font draws them; the open timelines are drawn anew
    Q_PROPERTY(bool twemoji READ twemoji WRITE setTwemoji NOTIFY twemojiChanged)
    Q_PROPERTY(bool loggedIn READ loggedIn NOTIFY stateChanged)
    Q_PROPERTY(bool loggingIn READ loggingIn NOTIFY stateChanged)
    // logged in from the login page in this run (not a restored session):
    // a new device of the account, which the UI offers to verify once
    Q_PROPERTY(bool newLogin READ newLogin NOTIFY stateChanged)
    // the shown account's server lets new devices in by QR code (Link a new
    // device), and keeps the rendezvous for a code shown here
    // the shown account syncs the classic way (/sync): its server has no
    // sliding sync, or it is switched off for it (setClassicSync)
    Q_PROPERTY(bool classicSync READ classicSync NOTIFY stateChanged)
    Q_PROPERTY(bool deviceLogin READ deviceLogin NOTIFY stateChanged)
    Q_PROPERTY(bool qrRendezvous READ qrRendezvous NOTIFY stateChanged)
    Q_PROPERTY(bool notificationsOff READ notificationsOff NOTIFY stateChanged)
    // the phone's clock in 24 hours (else 12, with AM/PM): formatTime follows it
    Q_PROPERTY(bool hours24 READ hours24 NOTIFY hours24Changed)
    Q_PROPERTY(int verifiedVersion READ verifiedVersion NOTIFY verifiedUsersChanged)
    // the shown account's rules on its server (Settings > App >
    // Notifications): account_notifications without "ev"; {} until known
    Q_PROPERTY(QVariantMap accountNotifications READ accountNotifications NOTIFY stateChanged)
    Q_PROPERTY(QString userId READ userId NOTIFY stateChanged)
    Q_PROPERTY(QString homeserver READ homeserver NOTIFY stateChanged)
    Q_PROPERTY(QString logoutReason READ logoutReason NOTIFY stateChanged)
    // the user whose store was kept when the server ended the session
    Q_PROPERTY(QString keptUser READ keptUser NOTIFY stateChanged)
    // the saved session could not be opened: the store's key did not come
    // (Secrets locked, its prompt not answered); retryRestore() asks again
    Q_PROPERTY(bool restoreFailed READ restoreFailed NOTIFY stateChanged)
    Q_PROPERTY(bool restoring READ restoring NOTIFY stateChanged)
    // the store's key is gone from Secrets while stores it encrypted are
    // here (audit SEC3): the app asks before starting over (startOverStore)
    Q_PROPERTY(bool storeKeyLost READ storeKeyLost NOTIFY storeKeyLostChanged)
    // the store's key not there yet, and asked for again by itself
    // (StoreKeyGuard::asksAgainByItself): the start page says it waits;
    // promptMissing: the device lock check failed without a prompt, the
    // phone's security prompt (lipstick-security-ui) is not running
    Q_PROPERTY(bool keyAskedByItself READ keyAskedByItself NOTIFY keyStateChanged)
    Q_PROPERTY(bool securityPromptMissing READ securityPromptMissing NOTIFY keyStateChanged)
    // the call page is dark at the ear (see CallState)
    Q_PROPERTY(bool callDark READ callDark NOTIFY callDarkChanged)
    // the lock screen is up (MCE's tklock mode): a ringing call's page then
    // goes over it in a window of its own (showOverLock)
    Q_PROPERTY(bool screenLocked READ screenLocked NOTIFY screenLockedChanged)
    Q_PROPERTY(QString syncState READ syncState NOTIFY syncStateChanged)
    Q_PROPERTY(QString verificationState READ verificationState NOTIFY encryptionChanged)
    Q_PROPERTY(QString recoveryState READ recoveryState NOTIFY encryptionChanged)
    // how the local store is kept: encrypted, unencrypted, no_secrets,
    // secrets_refused (another app holds Rustrx's place in Secrets, SEC2);
    // "" before login
    Q_PROPERTY(QString storeState READ storeState NOTIFY encryptionChanged)
    // restricted mode (PrivateSettings' restrictedMode, Settings > Privacy):
    // on, and whether it can be switched on here: the store key from
    // sailfish-secrets and every logged-in account's store encrypted
    Q_PROPERTY(bool restrictedMode READ restrictedMode NOTIFY restrictedModeChanged)
    Q_PROPERTY(bool restrictedAvailable READ restrictedAvailable NOTIFY restrictedModeChanged)
    Q_PROPERTY(QString openRoomId READ openRoomId NOTIFY openRoomChanged)
    Q_PROPERTY(int unreadTotal READ unreadTotal NOTIFY unreadChanged)
    Q_PROPERTY(int unreadChats READ unreadChats NOTIFY unreadChanged)
    // unreadTotal is a floor: one of its rooms counts only a floor ("20+")
    // the cover's: a low priority room counts its mentions only (Sharks'
    // wish, 0.9.2); the room list's badges and Mark all as read go by the above
    Q_PROPERTY(int coverUnread READ coverUnread NOTIFY unreadChanged)
    Q_PROPERTY(int coverChats READ coverChats NOTIFY unreadChanged)
    Q_PROPERTY(bool coverFloor READ coverFloor NOTIFY unreadChanged)
    // the shown account's lists: they change with the account
    Q_PROPERTY(RoomModel *rooms READ rooms NOTIFY shownAccountChanged)
    Q_PROPERTY(RoomModel *people READ people NOTIFY shownAccountChanged)
    Q_PROPERTY(RoomModel *favourites READ favourites NOTIFY shownAccountChanged)
    // everything in one list, for those who do not want rooms and people apart
    Q_PROPERTY(RoomModel *all READ all NOTIFY shownAccountChanged)
    // the joined spaces (invitations to spaces stay with the rooms' invitations)
    Q_PROPERTY(RoomModel *spaces READ spaces NOTIFY shownAccountChanged)
    // every joined room and chat, whatever the filter: what sharing offers
    Q_PROPERTY(RoomModel *targets READ targets NOTIFY shownAccountChanged)
    // the same for every logged-in account, each row with its `account`:
    // what sharing offers with several accounts (0.8 audit); filled only
    // while a page follows it (followAllTargets)
    Q_PROPERTY(RoomModel *allTargets READ allTargets CONSTANT)
    // every account with a login (or one the server ended), in the order
    // they were added: { key, user_id, name, avatar, avatar_v, logged_in,
    // shown, unread }
    Q_PROPERTY(QVariantList accounts READ accounts NOTIFY accountsChanged)
    // with two or more accounts: each one's short name (its user id's local
    // part) by its key as a string, for the merged view's rows; changes
    // only with the accounts, not with their unread counts
    Q_PROPERTY(QVariantMap accountMarks READ accountMarks NOTIFY accountMarksChanged)
    // the shown account's key (Account::key)
    Q_PROPERTY(int accountKey READ accountKey NOTIFY shownAccountChanged)
    // unread chats in the accounts not shown (the account button's dot)
    Q_PROPERTY(int otherUnread READ otherUnread NOTIFY accountsChanged)
    // all accounts in one list: the tabs show every account's rooms, each
    // opened in its own account (off by default); colourAccounts marks the
    // rows with their account's colour while it is on (on by default)
    Q_PROPERTY(bool mergedView READ mergedView WRITE setMergedView NOTIFY mergedViewChanged)
    Q_PROPERTY(bool colourAccounts READ colourAccounts WRITE setColourAccounts NOTIFY mergedViewChanged)
    Q_PROPERTY(TimelineModel *timeline READ timeline CONSTANT)
    // push through UnifiedPush (Foghorn), the stand-in's lighter successor;
    // the shown account's (each account registers its own)
    Q_PROPERTY(UnifiedPush *push READ push NOTIFY shownAccountChanged)
    // classic 1:1 calls (m.call.*, WebRTC through GStreamer)
    Q_PROPERTY(Voip *voip READ voip CONSTANT)
    // a native call (MatrixRTC without the WebView, NativeCall.h): Voip's
    // face, the call in the core
    Q_PROPERTY(NativeCall *rtc READ rtc CONSTANT)
    // where a call is heard: the route button's devices (CallRoute.h)
    Q_PROPERTY(CallRoute *callRoute READ callRoute CONSTANT)
    // others' presence and status messages (Presence.h)
    Q_PROPERTY(Presence *presence READ presence CONSTANT)
    // the open thread's messages (root and replies), beside the room's
    Q_PROPERTY(TimelineModel *thread READ thread CONSTANT)
    // the room's media and files (openMedia): its pictures and videos, its
    // files, each newest first, as the chat's rows
    Q_PROPERTY(TimelineModel *galleryPictures READ galleryPictures CONSTANT)
    Q_PROPERTY(TimelineModel *galleryFiles READ galleryFiles CONSTANT)
    // the first list is in; a page of older ones is on its way; there are
    // older ones to ask for (mediaMore)
    Q_PROPERTY(bool galleryLoaded READ galleryLoaded NOTIFY galleryChanged)
    Q_PROPERTY(bool galleryLoading READ galleryLoading NOTIFY galleryChanged)
    Q_PROPERTY(bool galleryMore READ galleryMore NOTIFY galleryChanged)
    // changes whenever a thread is marked seen (bindings read it to update)
    // open requests to join the rooms and spaces we may invite to, each
    // { room_id, room_name, is_space, event_id, user_id, name, reason, ts, seen }
    Q_PROPERTY(QVariantList knockRequests READ knockRequests NOTIFY knockRequestsChanged)
    // every logged-in account's, each with its account's key ("account"):
    // the merged view's requests to join
    Q_PROPERTY(QVariantList allKnockRequests READ allKnockRequests NOTIFY allKnockRequestsChanged)
    // the inbox (RoomLists::inbox): the shown account's unread mentions,
    // invitations and requests to join, newest first; allInbox: every
    // logged-in account's in one, each item with its account ("account")
    Q_PROPERTY(QVariantList inbox READ inbox NOTIFY inboxChanged)
    Q_PROPERTY(QVariantList allInbox READ allInbox NOTIFY allInboxChanged)
    Q_PROPERTY(QString coreVersion READ coreVersion CONSTANT)
    Q_PROPERTY(bool downscaleImages READ downscaleImages WRITE setDownscaleImages NOTIFY settingsChanged)
    Q_PROPERTY(int metadataLevel READ metadataLevel WRITE setMetadataLevel NOTIFY settingsChanged)
    // videos sent smaller: 0 as they are, 1 to 4 Large to Tiny (Keys::kVideoTierEdge)
    Q_PROPERTY(int videoTier READ videoTier WRITE setVideoTier NOTIFY settingsChanged)
    // the rooms with a video being made smaller: room id -> percent done (-1 not known)
    Q_PROPERTY(QVariantMap shrinkingVideos READ shrinkingVideos NOTIFY shrinkingVideosChanged)
    // the order of the room lists: "activity", "unread" (unread first) or "name"
    // the tab the filter menu works on: its order and switches are its own
    Q_PROPERTY(QString currentTab READ currentTab WRITE setCurrentTab NOTIFY settingsChanged)
    Q_PROPERTY(QString sortOrder READ sortOrder WRITE setSortOrder NOTIFY settingsChanged)
    // with any order: favourites first; low priority rooms last
    Q_PROPERTY(bool favsOnTop READ favsOnTop WRITE setFavsOnTop NOTIFY settingsChanged)
    Q_PROPERTY(bool lowLast READ lowLast WRITE setLowLast NOTIFY settingsChanged)
    Q_PROPERTY(bool hideMuted READ hideMuted WRITE setHideMuted NOTIFY settingsChanged)
    Q_PROPERTY(bool unreadOnly READ unreadOnly WRITE setUnreadOnly NOTIFY settingsChanged)
    Q_PROPERTY(bool mentionsOnly READ mentionsOnly WRITE setMentionsOnly NOTIFY settingsChanged)
    Q_PROPERTY(bool invitesOnly READ invitesOnly WRITE setInvitesOnly NOTIFY settingsChanged)
    Q_PROPERTY(bool lowOnly READ lowOnly WRITE setLowOnly NOTIFY settingsChanged)
    // the debug log in the data folder (on until 1.0; Settings)
    Q_PROPERTY(bool debugLog READ debugLog WRITE setDebugLog NOTIFY settingsChanged)
    // calls through the server's relay only (Settings > Privacy)
    Q_PROPERTY(bool callsRelayOnly READ callsRelayOnly WRITE setCallsRelayOnly NOTIFY settingsChanged)
    // the push pause (Settings > App > Notifications), on by default
    Q_PROPERTY(bool pushPause READ pushPause WRITE setPushPause NOTIFY settingsChanged)
    // a public STUN server for classic calls where the server has no relay (off by default)
    Q_PROPERTY(bool callsFallbackStun READ callsFallbackStun WRITE setCallsFallbackStun NOTIFY settingsChanged)
    // the lists show only rooms whose name or address contains this (not kept)
    Q_PROPERTY(QString roomFilter READ roomFilter WRITE setRoomFilter NOTIFY roomFilterChanged)
    // the filter by space: a space's row key from the spaces list (uid or
    // room_id), "" for none; its name for the menu (RoomLists)
    Q_PROPERTY(QString spaceFilter READ spaceFilter WRITE setSpaceFilter NOTIFY roomFilterChanged)
    Q_PROPERTY(QString spaceFilterName READ spaceFilterName NOTIFY roomFilterChanged)
    // the filter by tag (RoomLists::tagFilter) and the tags to offer
    Q_PROPERTY(QString tagFilter READ tagFilter WRITE setTagFilter NOTIFY roomFilterChanged)
    Q_PROPERTY(QStringList tagNames READ tagNames NOTIFY roomFilterChanged)
    // what the shown account's lists leave out (RoomLists::Hidden):
    // { space_rooms, spaces, tags }, each a list of room ids or tag names
    Q_PROPERTY(QVariantMap hiddenLists READ hiddenLists NOTIFY roomFilterChanged)
    // notifications with the app closed: a stand-in, started with the session
    // and when the app is closed, wakes every few minutes
    Q_PROPERTY(bool background READ background WRITE setBackground NOTIFY settingsChanged)
    // this process is the stand-in: no window, ever
    Q_PROPERTY(bool standIn READ standIn CONSTANT)
    // the stand-in or a process a push woke: no window
    Q_PROPERTY(bool windowless READ windowless CONSTANT)
    // an update was installed under this process (InstallCheck.h): its
    // core and texts are the old ones, so it is closed and opened again
    Q_PROPERTY(bool outdated READ outdated NOTIFY outdatedChanged)
    // this app's D-Bus name, object and interface (Keys.h), for the
    // notification actions that call back into it
    Q_PROPERTY(QString busName READ busName CONSTANT)
    Q_PROPERTY(QString objectPath READ objectPath CONSTANT)
    Q_PROPERTY(QString interfaceName READ interfaceName CONSTANT)
    // the push connector's bus name: a notification's action sent there wakes
    // the window-less push process when no Rustrx runs (D-Bus activation),
    // instead of opening the app
    Q_PROPERTY(QString connectorName READ connectorName CONSTANT)

public:
    explicit Rustrx(const QString &dataDir, QObject *parent = nullptr);
    ~Rustrx();

    bool ready() const { return m_cur->ready; }
    bool sessionSaved() const { return m_sessionSaved; }
    bool roomsLoaded() const { return !m_cur->firstRooms; }
    bool loggedIn() const { return m_cur->loggedIn; }
    bool loggingIn() const { return m_cur->loggingIn; }
    bool newLogin() const { return m_cur->newLogin; }
    bool deviceLogin() const { return m_cur->deviceLogin; }
    bool classicSync() const { return m_cur->classicSync; }
    // the shown account to the classic sync (or back to the server's
    // choice); its session restarts
    Q_INVOKABLE void setClassicSync(bool classic);
    bool qrRendezvous() const { return m_cur->qrRendezvous; }
    bool notificationsOff() const { return m_cur->notificationsOff; }
    QVariantMap accountNotifications() const { return m_cur->notificationRules; }
    QString userId() const { return m_cur->userId; }
    QString homeserver() const { return m_cur->homeserver; }
    QString syncState() const { return m_cur->syncState; }
    QString logoutReason() const { return m_cur->logoutReason; }
    QString keptUser() const { return m_cur->keptUser; }
    bool restoreFailed() const { return m_cur->restoreFailed; }
    bool restoring() const { return m_cur->restoring; }
    QVariantList accounts() const;
    QVariantMap accountMarks() const { return m_accountMarks; }
    int accountKey() const { return m_cur->key; }
    int otherUnread() const;
    bool mergedView() const { return m_mergedView; }
    void setMergedView(bool on);
    bool colourAccounts() const { return m_colourAccounts; }
    void setColourAccounts(bool on);
    // show another account (its key); not away from a running call's account
    Q_INVOKABLE bool switchAccount(int key);
    // one more account: the login page for it (an account without a login
    // is used again before a new folder is made)
    Q_INVOKABLE void addAccount();
    // a command for that account (notifications act on theirs)
    Q_INVOKABLE void commandTo(int key, const QVariantMap &cmd);
    // a room of that account, as roomInfo has it for the shown one
    Q_INVOKABLE QVariantMap roomInfoIn(int key, const QString &roomId) const;
    Q_INVOKABLE bool accountLoggedIn(int key) const;
    // the account the classic call rings or runs on
    Q_INVOKABLE int voipAccount() const { return m_voipKey; }
    // a classic call from the shown account: it is that account's call
    // from its first event on
    // video: a video call, our camera on from the start (0.8.9)
    Q_INVOKABLE void placeCall(const QString &roomId, const QString &invitee, const QString &name, bool video = false);
    bool callDark() const;
    bool screenLocked() const;
    // a window (the call window, qml/pages/CallWindow.qml) shown full
    // screen over the lock screen and the device lock, as the phone app's
    // call: lipstick puts a window of category "call" in its alarm layer
    Q_INVOKABLE void showOverLock(QObject *window);
    // Answer and Decline on the call page of an Element Call ring (the
    // classic call's go to rustrx.voip), as the notification's buttons
    Q_INVOKABLE void answerRing(int account, const QString &roomId);
    Q_INVOKABLE void declineRing(int account, const QString &roomId, const QString &eventId);
    // A native call in this room of the shown account: rings the other
    // member of a direct chat, or `answer`s their ring or joins the running
    // call (docs/CALLS.md "Native calls")
    Q_INVOKABLE void startNativeCall(const QString &roomId, const QString &peerName, bool answer);
    // "Direct Matrix call" in a direct chat: the core picks what the other member
    // speaks (rtc_pick, docs/CALLS.md "Which call"), then a native call or a
    // classic one starts; directCallPlaced when it has
    Q_INVOKABLE void directCall(const QString &roomId, const QString &invitee, const QString &name);
    Q_INVOKABLE void retryRestore();
    // "Start over" in the dialog for a lost store key: a new key, the old
    // stores kept aside (StoreKeyGuard::moveAside), every account asked
    // again; the sessions they had need a new login
    Q_INVOKABLE void startOverStore();
    bool storeKeyLost() const { return m_storeKeyLost; }
    bool keyAskedByItself() const;
    bool securityPromptMissing() const;
    // the proximity sensor during a call (see CallState)
    Q_INVOKABLE void setCallNear(bool near);
    // other apps' music paused while a call rings or runs, and played
    // again after it (OtherPlayers; the app's window only)
    Q_INVOKABLE void holdOtherPlayers(bool on);
    QString verificationState() const { return m_cur->verificationState; }
    QString recoveryState() const { return m_cur->recoveryState; }
    QString storeState() const { return m_cur->storeState; }
    QString openRoomId() const { return m_openRoomId; }
    int unreadTotal() const;
    int unreadChats() const;
    int coverUnread() const;
    int coverChats() const;
    bool coverFloor() const;
    RoomModel *rooms() const;
    RoomModel *people() const;
    RoomModel *favourites() const;
    RoomModel *all() const;
    RoomModel *spaces() const;
    RoomModel *targets() const;
    TimelineModel *timeline() const { return m_timeline; }
    TimelineModel *thread() const { return m_thread; }
    // a thread beside the open room: its messages come into `thread`
    Q_INVOKABLE void openThread(const QString &roomId, const QString &root);
    Q_INVOKABLE void closeThread();
    TimelineModel *galleryPictures() const { return m_galleryPictures; }
    TimelineModel *galleryFiles() const { return m_galleryFiles; }
    bool galleryLoaded() const { return m_galleryLoaded; }
    bool galleryLoading() const { return m_galleryLoading; }
    bool galleryMore() const { return m_galleryMore; }
    // a room's media and files into galleryPictures and galleryFiles, live
    // until closeMedia; mediaMore asks for a page of older ones
    Q_INVOKABLE void openMedia(const QString &roomId);
    Q_INVOKABLE void mediaMore();
    Q_INVOKABLE void closeMedia();
    // the camera page's 16:9 sizes for video, as Jolla's camera picks them
    // (CameraSizes.h): "video" and "viewfinder", each an invalid size where
    // the camera offers none; `camera` is the page's Camera item, loaded
    Q_INVOKABLE QVariantMap wideSizes(QObject *camera, int screenWidth) const;
    // A link's preview in a room's message: { title, site, image_path }
    // once the core answered (title or picture may be missing), empty
    // until then and where there is none. The first call asks the core,
    // where "Link previews" (Settings > Privacy) allows it in this room;
    // linkPreviewArrived(url) says when the answer is in.
    Q_INVOKABLE QVariantMap linkPreview(const QString &roomId, const QString &url);
    QVariantList knockRequests() const;
    QVariantList allKnockRequests() const;
    QVariantList inbox() const;
    QVariantList allInbox() const;
    // a start-up step from QML on the perf: clock (Perf.h)
    Q_INVOKABLE void perf(const QString &step);
    QString coreVersion() const;
    bool downscaleImages() const;
    void setDownscaleImages(bool on);
    int metadataLevel() const;
    void setMetadataLevel(int level);
    int videoTier() const;
    void setVideoTier(int tier);
    QVariantMap shrinkingVideos() const;
    QString currentTab() const;
    void setCurrentTab(const QString &kind);
    QString sortOrder() const;
    void setSortOrder(const QString &order);
    bool favsOnTop() const;
    void setFavsOnTop(bool on);
    bool lowLast() const;
    void setLowLast(bool on);
    bool hideMuted() const;
    void setHideMuted(bool on);
    bool unreadOnly() const;
    void setUnreadOnly(bool on);
    bool mentionsOnly() const;
    void setMentionsOnly(bool on);
    bool invitesOnly() const;
    void setInvitesOnly(bool on);
    bool lowOnly() const;
    void setLowOnly(bool on);
    // the switch as it is kept, and as it acts: never in restricted mode
    bool debugLogKept() const;
    bool debugLog() const;
    void setDebugLog(bool on);
    bool restrictedMode() const;
    bool restrictedAvailable() const;
    bool pushPause() const;
    void setPushPause(bool on);
    bool callsRelayOnly() const;
    void setCallsRelayOnly(bool on);
    bool callsFallbackStun() const;
    void setCallsFallbackStun(bool on);
    // the logs in one text file in the app's cache, anonymised, for the
    // testing room (post_log) and the share sheet; its path
    Q_INVOKABLE QString shareableLog();
    // how far back the debug log reaches: its oldest line's time (ms), 0 if none
    Q_INVOKABLE qint64 logSince() const;
    // the debug log emptied and its shared copies removed
    Q_INVOKABLE int clearLog();
    QString roomFilter() const;
    void setRoomFilter(const QString &text);
    QString spaceFilter() const;
    void setSpaceFilter(const QString &key);
    QString spaceFilterName() const;
    QString tagFilter() const;
    void setTagFilter(const QString &tag);
    QVariantMap hiddenLists() const;
    // the shown account's: a space's rooms in the lists or not, a space in
    // the Spaces tab or not, a tag's rooms in the lists or not
    Q_INVOKABLE void setSpaceRoomsShown(const QString &roomId, bool shown);
    Q_INVOKABLE void setSpaceHidden(const QString &roomId, bool hidden);
    Q_INVOKABLE void setTagRoomsShown(const QString &tag, bool shown);
    QStringList tagNames() const;
    bool background() const;
    void standInLeaveForPush();
    void setBackground(bool on);
    bool standIn() const { return m_handover.standIn(); }
    bool windowless() const { return m_handover.standIn() || m_handover.pushWake(); }
    static QString busName();
    static QString objectPath();
    static QString interfaceName();
    static QString connectorName();
    void setStandIn(bool on) { m_handover.setStandIn(on); }
    bool outdated() const { return m_outdated; }
    void setOutdated()
    {
        if (m_outdated)
            return;
        m_outdated = true;
        emit outdatedChanged();
    }
    // a process the distributor started for one push (no window, no sync)
    void setPushWake(bool on) { m_handover.setPushWake(on); }
    UnifiedPush *push() const { return m_cur->push; }
    // the first account's, which exports the connector
    UnifiedPush *firstPush() const { return m_push; }
    // push on or off, for every account (Settings, "when Rustrx is closed")
    Q_INVOKABLE void setPushEnabled(bool on);
    Voip *voip() const { return m_voip; }
    NativeCall *rtc() const { return m_rtc; }
    CallRoute *callRoute() const { return m_callRoute; }
    Presence *presence() const { return m_presence; }
    // the file the stand-in's unit looks for (in the sandbox's own config folder)
    static QString backgroundFlagPath() { return Handover::backgroundFlagPath(); }
    // asks for a user unit through its path unit (Handover::request)
    static bool request(const char *file) { return Handover::request(file); }
    // what the stand-in passed on: the room, link or share to show
    void takeHandover() { m_handover.takeHandover(); }
    // a window-less process on its way out, its core stopped: the calls
    // still queued (BusLeave) only hand over to the app; the core's events
    // other than its log, and the actions that need the core, are dropped
    void setLeaving() { m_leaving = true; }
    // the end of this process (every quit but the dev hook's): it stays,
    // headless, until each notification reply it took has its answer, at
    // the most capMs from now (ReplyWait), then quits; a second call can
    // only bring the end nearer
    void leaveWithin(qint64 capMs);
    // SIGTERM: as Quit, with the short wait (ReplyWait::kSignalHoldMs)
    void quitForSignal();
    // the app's window closed: as Quit, with the reply's full hold
    void quitForWindowClosed();
    // a quit has begun (it may be waiting for a reply's answer)
    bool quitting() const { return m_quitDeadline >= 0; }
    // the objects that take D-Bus calls on the bus name (BusLeave)
    QList<QObject *> busObjects() const;
    // called by the share adaptor
    void receiveShare(const QStringList &files, const QString &text);
    // a file:// URL as a local path; a path stays as it is
    static QString localPath(const QString &path);
    // the settings file, in the app's own config folder: the sandbox keeps
    // only that one, a file next to it is lost when the app ends
    static QString settingsFile();

    Q_INVOKABLE void command(const QVariantMap &cmd);
    Q_INVOKABLE void loginPassword(const QString &user, const QString &password, const QString &homeserver);
    // donePage (also for loginOauth): the text the browser shows once it
    // came back, translated in QML (qtTrId from here stays the raw id)
    Q_INVOKABLE void loginSso(const QString &user, const QString &homeserver, const QString &idp,
                              const QString &donePage);
    // through the server's account service in the browser (OAuth); signup:
    // its page offers to make an account first
    Q_INVOKABLE void loginOauth(const QString &user, const QString &homeserver, bool signup,
                                const QString &donePage);
    // with a QR code a logged-in device scans (qrLogin carries the progress)
    Q_INVOKABLE void loginQr(const QString &user, const QString &homeserver);
    // a picture of the camera page (grabToImage's result): a QR code in it
    // goes to the shown account (qr_scanned) and true comes back; with a
    // verification's flow id it is that verification's code instead
    // (verification_scan_qr)
    Q_INVOKABLE bool readQr(QObject *grab, const QString &verificationFlow = QString());
    // a QR code in the picture as text (a matrix.to link, a Matrix ID),
    // "" for none or for one that is not text: what QML opens with it
    Q_INVOKABLE QString readQrText(QObject *grab);
    // the room list's badge: whether account (its key; -1 the shown one)
    // verified userId; verifiedVersion changes with every new list
    Q_INVOKABLE bool verifiedIn(int account, const QString &userId) const;
    int verifiedVersion() const { return m_verifiedVersion; }
    // the phone's time zone (IANA), and the time now in one, as message
    // times are (formatTime); "" for a zone the phone does not know
    Q_INVOKABLE QString systemTimeZone() const;
    Q_INVOKABLE QString timeIn(const QString &timeZone) const;
    // a person's presence asked for where the sync brings none (a members
    // list's rows), at most once a minute each (Presence::claim)
    Q_INVOKABLE void askPresence(const QString &userId);
    Q_INVOKABLE void probeServer(const QString &user, const QString &homeserver);
    // hide: the kinds of change that stay out of its timeline ("joins",
    // "invites", "knocks", "profiles", "room"; app.hiddenKinds, Settings >
    // App > Chat view or the room's own choice; the core's hidden_mask)
    Q_INVOKABLE void openRoom(const QString &roomId, const QStringList &hide = QStringList());
    // the open room's history around an event instead of its newest
    // messages (a jump to a date): the rows go at once, the next ones are
    // the history there; openRoom brings the newest messages back
    Q_INVOKABLE void openRoomAt(const QString &roomId, const QString &eventId, const QStringList &hide = QStringList());
    Q_INVOKABLE void closeRoom();
    // emotes: the custom emoji the text uses, shortcode to mxc address
    // threadRoot: into that thread
    // options: markdown (default true), emote and effect (a chat effect's
    // msgtype), as the slash commands set them;
    // mentions ({user_id, name}) and rooms ({room_id, name}) picked while typing
    Q_INVOKABLE void sendText(const QString &roomId, const QString &body, const QString &replyTo,
                              const QVariantMap &emotes = QVariantMap(), const QString &threadRoot = QString(),
                              const QVariantMap &options = QVariantMap());
    // a custom emoji's cached picture (file://), or "" while it is fetched
    // (emoteReady follows)
    Q_INVOKABLE QString emotePath(const QString &mxc);
    // a notification's icon: the picture at path rounded with radius (a
    // share of the side, 0 square) as a file of its own, or "" without one
    Q_INVOKABLE QString notificationIcon(const QString &path, qreal radius) const;
    // the phone's tones as files, [{ filePath, fileName }] by name: the
    // sound picker's list where Sailfish.Ambience's ToneModel gives none
    // (inside sailjail it came back empty on the C2, 12-08)
    Q_INVOKABLE QVariantList systemTones() const;
    // a received picture's file as an Image's source: "file://" + path, or
    // one that fails to load when the picture is too large to decode
    // (PixelGate, audit UC3); "" for none
    Q_INVOKABLE QString picture(const QString &path) const;
    // whether a received file's bytes are a picture the chat draws (JPEG,
    // PNG, GIF, WebP; audit UC2): any other shows as a file
    Q_INVOKABLE bool isPicture(const QString &path) const;
    // a received picture's file onto the clipboard as an image (Copy
    // picture); false when it cannot be drawn (no picture, past PixelGate)
    Q_INVOKABLE bool copyPicture(const QString &path) const;
    // whether a received file, saved, may be opened in the app
    // for its type (OpenCheck, audit UC5); else it is only saved
    Q_INVOKABLE bool mayOpen(const QString &path) const;
    // the video page's file: true when it is H.264 the hardware decoder
    // stalls on (Mp4::needsSoftwareH264), which then plays through
    // GStreamer's software decoder until called with "" (GstGuard)
    Q_INVOKABLE bool decodeVideoFor(const QString &path);
    // Service.qml's notifications as they are posted and closed: their
    // actions are taken only while they are up (NotifyGate::Posted)
    Q_INVOKABLE void notePosted(int account, const QString &roomId, const QString &eventId, const QStringList &emoji);
    // the event the room's notification went up with, by any Rustrx process ("" none)
    Q_INVOKABLE QString postedEvent(int account, const QString &roomId) const { return m_posted.roomEvent(account, roomId); }
    Q_INVOKABLE void noteClosed(int account, const QString &roomId);
    // a notification's reply that will not be sent (its account not logged
    // in in time, or a push-woken process at the end of its hold): its
    // "not sent" line, through replyFailed
    Q_INVOKABLE void replyGaveUp(int account, const QString &roomId);
    // the stand-in's line posted (true) or closed, by its Quit, a swipe or Rustrx
    Q_INVOKABLE void noteStandInLine(bool up);
    Q_INVOKABLE void noteRinging(int account, const QString &roomId, const QString &eventId, int forMs);
    Q_INVOKABLE void noteRingEnded(int account, const QString &roomId);
    // ms the room's ring has left (notified.json), 0 when it is over
    Q_INVOKABLE int ringLeftMs(int account, const QString &roomId) const;
    // Service.qml posted a call's notification; a ring (not a group call's
    // start) in a window-less process starts the app with the call
    Q_INVOKABLE void ringPosted(bool ring);
    // that list was there when the process started (not the first 0.8.4
    // run, when lines posted before the update are taken into it)
    Q_INVOKABLE bool notesKnown() const { return m_notesKnown; }
    bool devMode() const { return m_devMode; }
    // emoji as Twemoji pictures: in HTML for a StyledText (height in px),
    // and one emoji's picture ("" when there is none)
    Q_INVOKABLE QString emojify(const QString &html, int height) const;
    Q_INVOKABLE QString emojiUrl(const QString &emoji) const;
    // Twemoji's picture whatever the switch (the chat effects' art, and
    // whether a key is an emoji)
    Q_INVOKABLE QString twemojiPicture(const QString &emoji) const;
    bool twemoji() const;
    void setTwemoji(bool on);
    // spoiler: a picture or video covered until tapped (MSC4193)
    Q_INVOKABLE void sendFile(const QString &roomId, const QString &path, const QString &caption = QString(),
                              const QString &threadRoot = QString(), bool spoiler = false);
    // the photo or video the camera saved in the last minute, {path, video},
    // or empty (the composer's pill, NewMedia.h)
    Q_INVOKABLE QVariantMap newCameraMedia() const;
    // pictures and videos as one gallery message (MSC4274; Media::sendGallery)
    Q_INVOKABLE void sendGallery(const QString &roomId, const QStringList &paths, const QString &caption = QString(),
                                 const QString &threadRoot = QString(), bool spoiler = false);
    // a picture from the phone as the room's picture: upright, at most 512 px
    Q_INVOKABLE void setRoomAvatar(const QString &roomId, const QString &path);
    // a picture from the phone as one's own picture, prepared the same way
    Q_INVOKABLE void setOwnAvatar(const QString &path);
    // a picture from the phone as one's picture in one room only
    Q_INVOKABLE void setOwnRoomAvatar(const QString &roomId, const QString &path);
    // a picture (a chat's, or the gallery's, cropped square) as a custom
    // emoji in one's own pack, or in `pack` (room_id, state_key, type: a
    // room's, from the pack editor); where the crop dialog writes its square
    Q_INVOKABLE void addEmojiFrom(const QString &path, const QString &shortcode,
                                  const QVariantMap &pack = QVariantMap());
    Q_INVOKABLE QString emojiCropPath() const;
    Q_INVOKABLE void dropEmojiCrop(const QString &path);
    // whether the crop's square decodes: emojiCropChecked, error "" when it does
    Q_INVOKABLE void checkEmojiCrop(const QString &path);
    // replyTo: the message it answers (recorded while replying), or ""
    Q_INVOKABLE void sendVoice(const QString &roomId, const QString &path, qint64 durationMs,
                               const QString &caption = QString(), const QString &replyTo = QString());
    // index: a gallery message's item (MSC4274); -1 the event's own file
    Q_INVOKABLE void getMedia(const QString &roomId, const QString &eventId, bool thumb, int index = -1);
    // a copy in the folder for its kind (Pictures, Videos, Music,
    // Documents, else Downloads; SaveFolder.h), where other apps may read
    // it; answered by mediaExported
    Q_INVOKABLE void exportMedia(const QString &roomId, const QString &eventId, int index = -1);
    Q_INVOKABLE QVariantMap roomInfo(const QString &roomId) const;
    // the most recent room with unread messages, for the cover: {room_id,
    // account}, from the lists the tabs show (the merged view's across all
    // accounts, as the cover counts them; 0.8 audit); empty if none
    Q_INVOKABLE QVariantMap firstUnread() const;
    // every such room ({room_id, account}), for "Mark all as read"
    Q_INVOKABLE QVariantList unreadRooms() const;
    // allTargets kept up to date while on (a picker page is open)
    Q_INVOKABLE void followAllTargets(bool on);
    // something shared from another app, into a room of any account: the
    // files (pictures prepared as always), the text as the caption of a
    // single file or as its own message
    Q_INVOKABLE void shareTo(int key, const QString &roomId, const QStringList &files, const QString &text);
    // pictures and videos queued on the confirmation page (the new photo's
    // pill, "Add more"): one gallery message into a room of any account,
    // the text its caption
    Q_INVOKABLE void shareGalleryTo(int key, const QString &roomId, const QStringList &files, const QString &text);
    // how many requests to join an account has open (its notification goes at none)
    Q_INVOKABLE int knockCountIn(int key) const;
    // a mention tapped in the inbox leaves it (RoomLists::dismissInbox);
    // account: its key, or -1 for the shown one
    Q_INVOKABLE void dismissInbox(int account, const QString &eventId);
    // HH:mm, or h:mm AM/PM where the phone's clock has 12 hours
    Q_INVOKABLE QString formatTime(const QVariant &ms) const;
    bool hours24() const;
    Q_INVOKABLE QString formatDate(const QVariant &ms) const;
    // unsent text per room, kept across pages and restarts
    // a thread's draft with its root (rootId), the room's without
    Q_INVOKABLE QString draft(const QString &roomId, const QString &rootId = QString()) const;
    Q_INVOKABLE void setDraft(const QString &roomId, const QString &text, const QString &rootId = QString());
    Q_INVOKABLE void closeWindow() { emit closeRequested(); }
    // the room a notification asked for; its account is shown first
    Q_INVOKABLE QString takePendingRoom();
    Q_INVOKABLE QString takePendingCall() { return m_handover.takePendingCall(); }
    // the requests' notification asked for them; their account is shown first
    Q_INVOKABLE bool takePendingKnocks();
    // a link or a share that arrived before QML was loaded
    Q_INVOKABLE QString takePendingUri() { return m_handover.takePendingUri(); }
    Q_INVOKABLE QVariantMap takePendingShare() { return m_handover.takePendingShare(); }

signals:
    void devModeChanged();
    void callDarkChanged();
    void screenLockedChanged();
    void shrinkingVideosChanged();
    // a dev command for the UI (see dev())
    void devUi(const QVariantMap &request);
    void stateChanged();
    void storeKeyLostChanged();
    void keyStateChanged();
    // the image packs offered in a room (custom emoji and stickers)
    void imagePacks(const QString &roomId, const QVariantList &packs);
    void emoteReady(const QString &mxc, const QString &path);
    void emojiCropChecked(const QString &path, const QString &error);
    // roomId: the room whose pack it went into, "" for one's own
    void emoteAdded(const QString &shortcode, const QString &roomId);
    // the pack editor (PacksPage): its list, a pack as written, a room
    // pack turned on or off for every room
    void packList(const QVariantMap &list);
    void packChanged(const QVariantMap &pack);
    void packEnabled(const QVariantMap &change);
    // someone calls (ring) or a group call starts (not ring); expiresMs: how
    // long it may ring
    // account: the key of the account it rings on
    void callRing(const QString &roomId, const QString &roomName, const QString &senderName,
                  bool ring, const QString &eventId, int expiresMs, int account);
    // answered or declined: the ringing notification goes
    void callAnswered(const QString &roomId);
    // "Direct Matrix call" started its call, native or classic: its page
    void directCallPlaced();
    // starting a call opened the room's calls to everyone (permissions)
    void callsAllowed(const QString &roomId);
    // a call start found calls closed to members where we may open them:
    // nothing started, the user is asked (call_start's allow_calls)
    void callsClosed(const QString &roomId, bool ownBlocked);
    void knockRequestsChanged();
    // any account's requests to join changed (knockCountIn)
    void accountKnocksChanged(int account);
    void allKnockRequestsChanged();
    void inboxChanged();
    void allInboxChanged();
    // a pushed message, fetched (the woken process shows it); account: whose.
    // provisional: its fetch waits (a missing room key), shown without the
    // text; the same event's next one updates that notification in place
    void pushNotification(const QString &roomId, const QString &eventId, const QString &roomName, const QString &senderName,
                          const QString &body, bool isDm, bool noisy, int account, bool provisional);
    // a provisional push notification's event shows nothing once fetched
    void pushRetracted(const QString &roomId, const QString &eventId, int account);
    // a push came, for any account (the woken process stays a while)
    void pushed();
    // a room's threads (thread_list): { root, latest, count }
    void threadList(const QString &roomId, const QVariantList &threads, bool loading);
    void galleryChanged();
    void linkPreviewArrived(const QString &url);
    // a space's rooms (from space_open), loading while pages come
    void spaceRooms(const QString &spaceId, const QVariantList &rooms, bool loading);
    // a room or space before joining: ok false when the server would not tell
    void roomPreview(const QVariantMap &preview);
    // asked to join (knocked)
    void knocked(const QString &roomId);
    // one's own request to join withdrawn (knock_withdraw)
    void knockWithdrawn(const QString &roomId);
    // a room's or space's link to share
    void roomLink(const QString &roomId, const QString &link);
    // a request to join that was not notified yet
    void newKnock(const QString &roomId, const QString &roomName, bool isSpace,
                  const QString &name, const QString &reason, int account);
    // the requests' notification was tapped
    void knocksRequested();
    // a verification's notification was tapped: the flow of that account
    void verificationRequested(const QString &flowId, int account);
    void roomsLoadedChanged();
    void twemojiChanged();
    void settingsChanged();
    void outdatedChanged();
    void roomFilterChanged();
    void syncStateChanged();
    void encryptionChanged();
    void restrictedModeChanged();
    void openRoomChanged();
    void unreadChanged();
    // `detail`: the core's event; a refusal the UI words itself carries
    // `reason` and its fields (insecure_http, other_account)
    void loginError(const QString &message, const QVariantMap &detail);
    void serverInfo(const QVariantMap &info);
    // a new account's next step, a forgotten password's ("register_step",
    // "password_reset"; RegisterPage, ResetPasswordPage)
    void registerStep(const QVariantMap &step);
    void passwordReset(const QVariantMap &step);
    // a web page to show in the browser (the single sign-on page); not
    // "openUrl", which is the D-Bus method below and shadowed it in QML
    void browserUrl(const QString &url);
    // an encryption reset waits for its approval on this page
    void identityResetApproval(const QString &url);
    void errorOccurred(const QString &cmd, const QString &message);
    // restricted mode held a message (the core's send_held refusal): the
    // window words it, in place of the core's English error
    void sendHeldRefused();
    // every account's (data.account), so a request to an account not shown
    // reaches the user and a flow survives a switch (0.9.4 F28): who
    // follows one filters by account and flow, as two accounts on this
    // phone verifying each other share the flow's id
    void verification(const QVariantMap &data);
    void sas(const QVariantMap &data);
    // a QR verification's step: shown (width, modules), scanned,
    // confirmed, reciprocated, done, cancelled (qr_verification)
    void qrVerification(const QVariantMap &data);
    // the people in the open room whose identity changed: {user_id, name,
    // state pin_violation or verification_violation} (identity_warnings)
    void identityWarnings(const QString &roomId, const QVariantList &warnings);
    // how the room's members' devices stand: state unsigned, verified or ""
    void roomTrust(const QString &roomId, const QString &trust, int unsignedMembers);
    // the room's outgoing key was dropped (discard_room_key)
    void roomKeyDiscarded(const QString &roomId);
    // one's own matrix.to link and its QR code: link, width, modules
    void ownQr(const QVariantMap &qr);
    void hours24Changed();
    void verifiedUsersChanged();
    void recoveryKey(const QString &key);
    void recoveryDone();
    void members(const QString &roomId, const QVariantList &members);
    // accountUrl: the account service's device list, "" without one
    // (removing a device then happens there, each device's manage_url)
    // removeInBrowser: no account service, a login by single sign-on only
    void devices(const QVariantList &devices, const QString &accountUrl, bool removeInBrowser);
    // a message forwarded: it is in toRoom's send queue
    void forwarded(const QString &roomId, const QString &eventId, const QString &toRoom);
    // a notification's reply reached the server, or did not (kept: its
    // text was added to the room's draft); any account
    void replySent(const QString &roomId, int account);
    void replyFailed(const QString &roomId, const QString &message, bool kept, int account);
    // someone new in a room this account moderates (the joins notification)
    void memberJoined(const QString &roomId, const QString &roomName, const QString &userId,
                      const QString &name, int account);
    void deviceDeleted(const QString &deviceId);
    // a removal the server confirms on its single sign-on page (url); back
    // from it, delete_device again with the session
    void deviceConfirmPage(const QString &deviceId, const QString &url, const QString &session);
    void searchResults(const QVariantMap &results);
    void roomSearchResults(const QVariantMap &results);
    // messages found across rooms, one account's answer (search_messages)
    void messageSearch(const QVariantMap &answer);
    // a live location share of ours: started, a position sent or not, over
    // ("live_location": room_id, live, until, sent, reason)
    void liveLocation(int account, const QVariantMap &state);
    // a room's permissions and settings (RoomInfoPage and the moderation pages)
    void roomSettings(const QVariantMap &settings);
    void roomUpgraded(const QString &roomId, const QString &replacement);
    void reported(const QVariantMap &what);
    void aliasAdded(const QString &roomId, const QString &alias);
    void spaceBanned(const QVariantMap &result);
    // a role or permission across a space's rooms: the preview, then the
    // outcome ("space_levels")
    void spaceLevels(const QVariantMap &result);
    // a restricted rule's spaces as just sent ("join_allow")
    void joinAllow(const QVariantMap &allow);
    void redactProgress(const QVariantMap &progress);
    void profile(const QVariantMap &profile);
    void dmReady(const QString &roomId, const QString &userId);
    void joined(const QString &roomId);
    // the debug log was posted (post_log): its room and event
    void logPosted(const QString &roomId, const QString &eventId);
    void paginated(const QString &roomId, bool atStart);
    // the open room's first page of history is in (ok) or could not be had
    void firstPage(const QString &roomId, bool ok);
    // newer history of a room opened at an event (paginate_forward)
    void paginatedForward(const QString &roomId, bool atEnd);
    // the server's event for a time, or why there is none (event_at_time)
    void eventAtTime(const QVariantMap &answer);
    // the rooms this account left (left_rooms)
    void leftRooms(const QVariantList &rooms);
    // a room's draft from the store, as the room opens
    void draftLoaded(const QString &roomId, const QString &text, const QString &threadRoot);
    void mediaExported(const QString &eventId, const QString &path);
    // count: the room's notifications now; account: whose room (every
    // account's lists notify, the shown one's and the others')
    // fresh: the notification may show the room's newest message (else
    // the count, and latestCame once that message is there)
    void newMessages(const QString &roomId, const QString &roomName, int count, int account, bool fresh);
    void latestCame(const QString &roomId, int account);
    void markReadRequested(const QString &roomId, int account);
    // the users this account ignores: {user_id, name}
    void ignoredUsers(const QVariantList &users);
    // one person for their page (user_info)
    void userInfo(const QVariantMap &info);
    // a person's picture large, its file (avatar_full)
    void avatarFull(const QString &userId, const QString &path);
    // the room's polls for the poll history: { room_id, polls, loading, more } (room_polls)
    void roomPolls(const QVariantMap &list);
    // the account's invite rule on its server (invite_rules): supported, block
    void inviteRules(const QVariantMap &rules);
    // an account's media preview setting (MSC4278, media_preview_config):
    // media_previews, invite_avatars; at its login and on every change
    void mediaPreviewConfig(int account, const QVariantMap &config);
    // the joined rooms a person is in too (shared_rooms)
    void sharedRooms(const QString &userId, const QVariantList &rooms);
    // an invitation held back: no profile found for the person
    // (invite with check): room_id, user_id, reason
    void inviteUnknown(const QVariantMap &ask);
    // some members' names in a room, { user id: name } (member_names)
    void memberNames(const QString &roomId, const QVariantMap &names);
    // a QR login's progress: state qr (width, modules), scanned, waiting
    // (user_code), syncing, done
    void qrLogin(const QVariantMap &progress);
    // letting a new device in by QR code: state qr (width, modules),
    // scanned, check (check_code), consent, syncing, done, refused
    // (reason), error (message)
    void qrGrant(const QVariantMap &progress);
    void replyRequested(const QString &roomId, const QString &text, int account);
    void reactRequested(const QString &roomId, const QString &eventId, const QString &key, int account);
    // a room's notifications went to none (read here or in another client)
    void roomRead(const QString &roomId, int account);
    // an invitation not notified before (also one that came while closed),
    // unless the account's Invitations switch is off
    void invited(const QString &roomId, const QString &roomName, const QString &inviter, bool direct, bool known, int account);
    // an invitation that is no longer one (joined, declined, elsewhere)
    void inviteGone(const QString &roomId, int account);
    // the accounts or their unread counts changed
    void accountsChanged();
    // logged out on this phone (not a session the server ended): Service.qml
    // closes the account's notifications
    void accountLoggedOut(int account);
    void accountMarksChanged();
    // another account is shown: its lists replace the others
    void shownAccountChanged();
    void mergedViewChanged();
    // a notification or a logout wants that account shown: the window
    // closes the other account's pages first, then calls switchAccount
    void showAccountRequested(int key);
    // who is typing in the open room, the own user left out; userIds
    // theirs in the same order (each name in its person's colour)
    void typing(const QString &roomId, const QStringList &names, const QStringList &userIds);
    // "all", "mentions", "mute" or "default" (the account's rule)
    void notificationMode(const QString &roomId, const QString &mode);
    // the room's "Ring me in this room" (the core's room_ring)
    void roomRing(const QString &roomId, bool ring);
    // whether one's own messages in the room are deleted after a while:
    // "off", "day", "week", "month" (the core's auto_delete)
    void autoDelete(const QString &roomId, const QString &after);
    // a room's choice for saving received media: "default", "save",
    // "never" (the core's auto_save)
    void autoSaveMode(const QString &roomId, const QString &mode);
    // one's own name and picture in one room (own_room_profile)
    void ownRoomProfile(const QVariantMap &profile);
    // what the server offers for the account itself (account_options)
    void accountOptions(const QVariantMap &options);
    void passwordChanged();
    void keysExported(const QString &path);
    void keysImported(int imported, int total);
    // a call: the Element Call page to show, widget API messages for it, its end
    void callUrl(const QString &roomId, const QString &url);
    void callMessage(const QString &data);
    void callEnded(const QString &roomId);
    // a message's source: its JSON as received, and its latest edit's
    void eventSource(const QString &eventId, const QString &json, const QString &edit);
    // a message's versions, newest first ({ts, body} or {ts, utd}); more:
    // older edits were left out
    void editHistory(const QString &eventId, const QVariantList &versions, bool more);
    // the whole-chat export (export_chat_full): after each page, and its
    // end ("chat_exported" or "chat_export_stopped", the event as it came)
    void chatExportProgress(const QVariantMap &ev);
    void chatExportDone(const QVariantMap &ev);
    // the search in a room back to a date (search_back): after each page
    // ("done" false, "pages", "oldest") and at the end ("done" true, "end":
    // date, start, limit, stopped or closed), the event as it came
    void searchBack(const QVariantMap &ev);
    // sizes in bytes: store, media_files, and the SDK's per-store sizes
    void storageInfo(const QVariantMap &info);
    // a notification was tapped: show this room
    void openRoomRequested(const QString &roomId);
    // show the window (a second launch, a notification, a link, a share)
    void activateRequested();
    // close the window as the tile's close does (debug and tests)
    void closeRequested();
    // the process is about to end for good: the stand-in's line goes
    void quitRequested();
    // a matrix: or matrix.to link to follow
    void matrixUriRequested(const QString &uri);
    // the share sheet hands over files (local paths) and/or a text
    void shareRequested(const QStringList &files, const QString &text);

public slots:
    // D-Bus net.mowerk.harbour_rustrx.openRoom, the notifications' action
    // kept until QML takes it: a cold start delivers the call before QML is loaded
    Q_SCRIPTABLE void openRoomFromNotification(const QString &roomId);
    // the same for a room of the account `account` (Account::key, as text:
    // a notification's arguments come as they were written); the app shows
    // that account first
    Q_SCRIPTABLE void openAccountRoom(const QString &account, const QString &roomId);
    // a second launch: true when this is the stand-in or a push-woken
    // process, which leaves at once, and the caller waits for the name to go
    // and becomes the app. Only with proof of the data folder's secret
    // (NotifyGate, NameProof::leaveToken):
    // anyone else could end the stand-in for good (exit 0 is not restarted)
    Q_SCRIPTABLE bool activateWith(const QString &secret);
    // the same without the secret, as before 0.8.4: shows the window, never quits
    Q_SCRIPTABLE bool activate();
    // the stand-in's notification: open the app. Open to any caller, as
    // openUrl([]) is, which does the same and is the launcher's
    Q_SCRIPTABLE void open();
    // an incoming call's notification: Answer opens the room and joins
    // the call (the room starts it once it is open: takePendingCall)
    Q_SCRIPTABLE void answerCall(const QString &roomId);
    Q_SCRIPTABLE void answerAccountCall(const QString &account, const QString &roomId);
    // the requests' notification: open the app on the list of requests
    Q_SCRIPTABLE void openKnocks();
    // the same for the requests of the account `account` (as text), shown first
    Q_SCRIPTABLE void openAccountKnocks(const QString &account);
    // another person's verification request (audit NET-6): its page, on a
    // tap of its notification, which only the app posts
    Q_SCRIPTABLE void openVerification(const QString &flowId);
    // the same for a request to the account `account` (as text), shown first
    // (0.9.4 F28)
    Q_SCRIPTABLE void openAccountVerification(const QString &account, const QString &flowId);
    // a room notification's "Mark as read" (Service.qml sends the receipt,
    // as the privacy setting has it, once logged in)
    Q_SCRIPTABLE void markRoomRead(const QString &roomId);
    Q_SCRIPTABLE void markAccountRoomRead(const QString &account, const QString &roomId);
    // a room notification's reply field (lipstick adds the typed text as
    // the last argument) and its emoji buttons
    Q_SCRIPTABLE void replyFromNotification(const QString &roomId, const QString &text);
    Q_SCRIPTABLE void reactFromNotification(const QString &roomId, const QString &eventId, const QString &key);
    Q_SCRIPTABLE void replyFromAccountNotification(const QString &account, const QString &roomId, const QString &text);
    Q_SCRIPTABLE void reactFromAccountNotification(const QString &account, const QString &roomId,
                                                   const QString &eventId, const QString &key);
    // Decline: the caller's clients are told (MSC4310)
    Q_SCRIPTABLE void declineCall(const QString &roomId, const QString &eventId);
    Q_SCRIPTABLE void declineAccountCall(const QString &account, const QString &roomId, const QString &eventId);
    // the stand-in's notification: Quit (after QML has closed that
    // notification); from a process of this user while that line is up
    // (NotifyGate::mayQuit), or from a shell while the dev flag is there
    // (tests). No secret in the arguments: a notification's arguments are
    // not private to Rustrx
    Q_SCRIPTABLE void quit();
    // D-Bus net.mowerk.harbour_rustrx.openUrl, the desktop file's handler for
    // matrix: links; the launcher icon calls it too, without a link
    Q_SCRIPTABLE void openUrl(const QStringList &urls);
    // D-Bus net.mowerk.harbour_rustrx.dev, for tests from a shell (ssh),
    // answered only while a file "dev-commands" is in the data folder (no
    // package puts it there). A JSON object in, a JSON answer out; only
    // the requests the test tooling sends, all else refused (DevHook.h):
    // {"cmd": "call_start" | "refresh_rooms"} goes to the core as if from
    // the UI; {"rooms": true} lists the rooms; {"state": true} tells the
    // open room and the connection; {"ui": "open_room" (room_id) | "back"
    // | "activate" | "settings" (tab)} goes to the UI; {"voip": ...}
    // drives a call; {"quit": true} quits.
    Q_SCRIPTABLE QString dev(const QString &json);

private slots:
    void handleEvent(const QVariantMap &ev);

private:
    static void eventCallback(void *ctx, const char *json);
    // a core for the account in `dir` (key: see Account), its lists wired
    Account *startAccount(int key, const QString &dir);
    Account *account(int key) const;
    // what every account's events change; the UI hears of it only for the shown one
    void handleAccountEvent(Account *a, const QString &type, const QVariantMap &ev);
    // the stand-in leaves when no account is logged in any more
    void leaveIfNobodyLoggedIn();
    // asks the window to show that account (nothing in a process without one)
    void requestShow(int key);
    void browserLoginEnded(Account *a, bool raise = true);
    // a notification's action over D-Bus: from a process of this user
    // (always true for a call that is not over D-Bus); the action's own
    // check that its notification is up follows
    bool fromNotifications(const char *what) const;
    void answerIn(int key, const QString &roomId);
    void declineIn(int key, const QString &roomId, const QString &eventId);
    void openVerificationIn(int key, const QString &flowId);
    // Answer or Decline on a call handed over that the app has not taken
    // yet (before its account's login): it is taken answered or declined
    bool markHandedRing(int key, const QString &roomId, const QString &how);
    // the notifications up, for their actions (in the data folder)
    NotifyGate::Posted m_posted;
    // the stand-in's own line: only while it is up is its Quit taken over D-Bus
    NotifyGate::StandInLine m_standInLine;
    bool m_leaving = false;
    // notification replies without an answer yet, and the quit waiting for them
    ReplyWait m_replies;
    qint64 m_quitDeadline = -1;
    bool m_lingerSaid = false;
    void leaveStep();
    // the stand-in leaves for push that works again (once)
    bool m_standInLeaving = false;
    bool m_outdated = false;
    // a call's action, or a dev command, that came while leaving: logged, not done
    bool leaving(const char *what) const;
    QObject *m_share = nullptr;
    bool m_notesKnown = false;
    bool m_devMode = false;
    void checkDevMode();
    // what picture() found per file
    mutable PixelGate::Cache m_pictures;
    // everything QML reads changed: after a switch
    void emitAllChanged();
    QString m_dataDir;
    QList<Account *> m_accounts;
    // the account shown; never null
    Account *m_cur = nullptr;
    // the merged view's list (display only) and its switches
    RoomLists *m_merged = nullptr;
    bool m_sessionSaved = false;
    bool m_mergedView = false;
    bool m_colourAccounts = true;
    // the lists the tabs show: the merged one while it is on
    RoomLists *shownLists() const;
    // the merged list fed anew from every logged-in account's rooms (full:
    // every tab sorted anew, as after a full `rooms` event)
    void refreshMerged(bool full = true);
    // allTargets fed anew, while followed
    void refreshAllTargets();
    // the dots of direct chats where sliding sync brings no presence: the
    // person of a direct chat (row, a room row of a), or of a's latest
    // few (askRecentDmPresence), asked for with get_presence, each at most
    // once a minute (Presence::claim); never for a classic sync, never
    // without a window (the stand-in, a push wake)
    void askDmPresence(Account *a, const QVariantMap &row);
    void askRecentDmPresence(Account *a);
    // the merged rows of refreshMerged and refreshAllTargets, kept for the next
    RoomLists::MergeCache m_mergeCache;
    // accountMarks made again from accounts()
    void updateAccountMarks();
    QVariantMap m_accountMarks;
    RoomModel *allTargets() const { return m_allTargets; }
    RoomModel *m_allTargets = nullptr;
    int m_allTargetsFollowers = 0;
    // the account the classic call is on (its events and commands)
    int m_voipKey = 0;
    // the account the native call runs on
    int m_rtcKey = 0;
    // a "Direct Matrix call" waiting for the core's pick: room_id, invitee, name
    // and the account
    QVariantMap m_directCall;
    // a call handed over by the stand-in, until its account is logged in
    QVariantMap m_pendingVoip;
    // handleEvent, looked up once for the queued calls from the core's threads
    QMetaMethod m_handleEvent;

    bool handStoreKeyOn(int flags = 0);
    void retryRestoreWith(int flags);
    // every account waiting for the key asks again; `quiet` (asked by
    // itself): the start page stays as it is unless the key comes
    void askKeyAgain(int flags, bool quiet);
    // a session waiting for the key asks again with no tap (0.9.4): the
    // app in front and the phone unlocked, nothing said no
    // (StoreKeyGuard::asksAgainByItself), waits growing to a minute
    bool askKeyByItself(const char *why);
    void scheduleKeyAsk();
    QTimer *m_keyAsk = nullptr;
    int m_keyAskAttempt = 0;
    bool m_keyAsking = false;
    // before a login: after a refusal (SEC2), a fresh place in Secrets
    void keyBeforeLogin();
    // what the last ask for the key gave (SecretStore::State)
    int m_keyState = 1;
    bool m_haveKey = false;
    bool m_storeKeyLost = false;
    QString m_openRoomId;
    // the open room's hidden kinds, as last asked (openRoom): a reopen
    // after restricted mode switched asks the same
    QStringList m_openHide;
    // before the lists and m_media, which use it
    QSettings m_settings;
    // the stand-in's and push-woken process's requests, the handover file
    Handover m_handover;
    // the first account's push
    UnifiedPush *m_push;
    Voip *m_voip;
    NativeCall *m_rtc;
    CallRoute *m_callRoute;
    CallState *m_callState;
    OtherPlayers *m_otherPlayers;
    Presence *m_presence;
    // "Notifications on this phone" off for the account (SilentAccounts),
    // and its push registration following that
    bool accountSilent(const Account *a) const;
    void applySilence();
    int m_verifiedVersion = 0;
    // the phone's 12/24 hour setting (ClockFormat)
    MDConfItem *m_timeFormat;
    // sending files and pictures, avatars, media downloads, emote pictures
    Media *m_media;
    TimelineModel *m_timeline;
    TimelineModel *m_thread;
    QString m_threadRoot;
    TimelineModel *m_galleryPictures;
    TimelineModel *m_galleryFiles;
    QString m_galleryRoomId;
    bool m_galleryLoaded = false, m_galleryLoading = false, m_galleryMore = false;
    void resetGallery(const QString &roomId);
    // the shown account's link previews by link (url_preview), and the
    // links asked for; forgotten at a switch, a Clear media and a change
    // of the setting
    QHash<QString, QVariantMap> m_previews;
    QSet<QString> m_previewsAsked;
    void forgetPreviews();
    // restricted mode switched (the private file's restrictedMode): the
    // cores' flag and clients, the debug log, the previews asked
    void applyRestricted();
    // the shown account's open room and thread asked again, from the
    // newest, after its core built its client anew (restricted_mode)
    void reopenAfterRebuild();
    // the core's auto_save_config for a: "Save received media", when it
    // went on, the media autoload setting, the size limit, the staging folder
    void pushAutoSave(Account *a);
    // the account "clear_media" went to: the rows' picture paths go when
    // its answer comes; -1 for none
    int m_mediaClearAccount = -1;
    QElapsedTimer m_since;   // start-up timing in the journal
    // perf: lines of the room being opened: 1 until its first snapshot, 2 until rows show
    void perfEvent(const QVariantMap &ev, const char *what) const;
    QElapsedTimer m_roomPerf;
    int m_roomPerfStage = 0;
    // perf: settled, once per window start
    QTimer *m_settle = nullptr;
    int m_settleCount = -1;
    // malloc_trim after a room is left or the app goes to the background
    QTimer *m_trim = nullptr;
    // the push pause: the wait out of front, and the safety check
    QTimer *m_pushPause = nullptr;
    QTimer *m_pushPauseCheck = nullptr;
    bool pushPauseFront() const;
    bool pushPauseWanted(const Account *a) const;
    void pushPauseUpdate();
    void pushPauseNow();
    void pushPauseResume(Account *a, const char *why);
};

#endif
