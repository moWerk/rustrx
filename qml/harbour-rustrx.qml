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
import QtQuick 2.6
import Rustrx 1.0
import Sailfish.Silica 1.0
import "pages"
import "call-gate.js" as CallGate
import "app-lock.js" as AppLockRules
import "components"
import "sender-colours.js" as SenderColours
import "media-previews.js" as MediaPreviews
import "voice.js" as Voice
import "roles.js" as Roles
import "hidden-kinds.js" as HiddenKinds
import "verify-way.js" as VerifyWay
import "backup-notice.js" as BackupNotice

ApplicationWindow {
    id: app

    // The login and the main page replace each other at the bottom of the
    // stack; everything else is pushed on top of the main page. The first
    // page is pushed in Component.onCompleted: the main page with a saved
    // session, built with the window instead of after the restore and
    // without a transition (0.8.2 audit, ST2); else the start page.
    Component { id: startPage; StartPage { } }
    // the main page was put first on a saved session, and the session has
    // not come yet: a restore that fails leaves it as from the start page
    property bool mainBeforeLogin
    cover: Qt.resolvedUrl("cover/CoverPage.qml")
    // portrait and landscape: the room list and the chats suit both (the
    // camera page keeps to portrait); "Lock to portrait" keeps every page
    // upright but the picture and video viewers, which allow both themselves,
    // and gives way while a slide-out keyboard is open
    allowedOrientations: Orientation.All
    _defaultPageOrientations: cfg.portraitOnly && !keyboardSlide.open ? Orientation.Portrait : Orientation.All
    // Labels show plain text unless they ask for StyledText: Silica's
    // default (AutoText) would turn a name like "Bob <img src=...>" into a
    // picture fetched from anywhere
    _defaultLabelFormat: Text.PlainText

    // the app-wide error line (friendlyError's sentences); pages call
    // app.showError(text) for an error that has no place of its own
    ErrorNotice { id: errorNotice }
    function showError(text) { errorNotice.show(text) }

    // The app lock (Settings > Privacy > Screen; src/AppLock.h): the
    // phone's own prompt, the security code or a fingerprint, once per run
    // when Rustrx opens (the author, 12-04); with "Lock after 30 sec idle"
    // (cfg.appLockIdle) also when it comes back after Tunables.appLockGraceMs
    // out of front. Locked, the shield covers the window and the cover shows
    // neither names nor counts; notifications stay as set. Fail closed
    // until the phone's answer about its code is in; a phone without a
    // code, or without the service, is not locked (its prompt would only
    // ask for a tap, or never come).
    property alias appLockService: appLock
    AppLock {
        id: appLock
        onGranted: {
            if (app.appLockTurningOn) {
                app.appLockTurningOn = false
                cfg.appLock = true
                return
            }
            app.appLocked = false
            app.appLockProblem = false
            app.appLockLeftAt = 0
        }
        onRefused: app.appLockTurningOn = false
        onFailed: {
            if (app.appLockTurningOn) { app.appLockTurningOn = false; return }
            app.appLockProblem = true
        }
        // known now, or the code changed: ask, or let go
        onCodeSetChanged: if (app.appLockOn) app.askUnlock()
        // locked from the first frame (a binding would also lock at once
        // when the switch is turned on)
        Component.onCompleted: app.appLocked = cfg.appLock
    }
    readonly property bool appLockOn: AppLockRules.lockOn(cfg.appLock, appLock.known, appLock.available, appLock.codeSet)
    property bool appLocked: false
    // the last prompt did not come (the shield says so)
    property bool appLockProblem: false
    // Service (another engine): no room counts as in front, and no presence
    // as online, behind the shield
    Binding { target: service; property: "appLocked"; value: app.appLocked }
    // the switch was tapped: on once the phone says yes
    property bool appLockTurningOn: false
    onAppLockOnChanged: {
        if (appLockOn) return
        appLocked = false
        appLockGrace.stop()
        if (!appLockTurningOn) appLock.cancel()
    }
    function turnOnAppLock() {
        if (appLock.asking) return
        appLockTurningOn = true
        //: the line in the phone's security code prompt when the app lock is turned on
        //% "Turn on the lock for Rustrx"
        appLock.ask(qsTrId("rustrx-la-app-lock-turn-on-prompt"))
    }
    function lockApp() {
        if (!appLockOn || appLocked) return
        appLocked = true
    }
    // nothing typed lands under the shield (a slide-out keyboard too): it
    // holds the focus while up (AppLockShield takes it back)
    onAppLockedChanged: if (appLocked) { Qt.inputMethod.hide(); appLockShield.forceActiveFocus() }
    // when Rustrx last left the front while unlocked (ms; 0: not since)
    property real appLockLeftAt: 0
    function askUnlock() {
        if (!AppLockRules.shouldAsk(appLocked, appLock.known, appLock.asking, Qt.application.active)) return
        appLockProblem = false
        //: the line in the phone's security code prompt when Rustrx is locked
        //% "Unlock Rustrx"
        appLock.ask(qsTrId("rustrx-la-app-unlock-prompt"))
    }
    Timer { id: appLockGrace; interval: Tunables.appLockGraceMs; onTriggered: if (cfg.appLockIdle) app.lockApp() }
    Connections {
        target: Qt.application
        onActiveChanged: {
            // the prompt itself takes Rustrx out of front: no new count then
            if (appLock.asking) return
            if (Qt.application.active) {
                appLockGrace.stop()
                // by the clock: the timer stands still while the phone sleeps
                if (AppLockRules.relockOnReturn(cfg.appLockIdle, app.appLockLeftAt, Date.now(), Tunables.appLockGraceMs)) app.lockApp()
                app.appLockLeftAt = 0
                app.askUnlock()
            } else if (app.appLockOn && cfg.appLockIdle && !app.appLocked) {
                app.appLockLeftAt = Date.now()
                // the cover and a peek are covered in time too, the phone awake
                appLockGrace.restart()
            }
        }
    }
    AppLockShield {
        id: appLockShield
        visible: app.appLocked
        asking: appLock.asking
        problem: app.appLockProblem
        onUnlock: app.askUnlock()
    }

    // the debug log into the Rustrx testing room (LogPostDialog): here, as
    // the post goes on after its dialog and Settings are gone
    property LogPost logPost: LogPost { }
    // our live location share, while it runs in the background too
    property LiveShare liveShare: LiveShare { }

    // the camera's photo or video last sent or dismissed from the composer's
    // pill: not offered again, in this room or another
    property string newMediaGone

    // the rows' "3m" age labels follow this clock
    property real now: Date.now()
    Timer { interval: Tunables.ageTickMs; repeat: true; running: Qt.application.active; onTriggered: app.now = Date.now() }

    // Source Sans 3 Semibold (Adobe, OFL), shipped unmodified: the system font
    // is the same design but installed only in ExtraLight and Light, so bold
    // text in it never got heavier (the unread badges)
    FontLoader { id: semiboldFont; source: Qt.resolvedUrl("fonts/SourceSans3-Semibold.ttf") }
    readonly property string semiboldFontFamily: semiboldFont.status === FontLoader.Ready ? semiboldFont.name : Theme.fontFamily

    // the user's settings in dconf (components/Settings.qml); the aliases
    // below are the names the pages use
    property alias settings: cfg
    Settings {
        id: cfg
        // the emoji used most: the picker's top row and a message's reactions
        onEmojiCountsChanged: app.favouriteEmoji = serviceBridge.call("favouriteEmoji")
    }
    // appearance, shared by every page and delegate
    property alias avatarCorners: cfg.avatarCorners
    // the avatars' corner radius as a share of the side (RoundMask)
    readonly property real avatarRadius: cfg.avatarCorners / 100
    // the chat's text size (Settings > App > Chat view): one factor on
    // Theme's sizes for the messages' text, names, time lines, quotes,
    // bubble padding and emoji, and the composer's text; a stored value
    // outside the slider's steps is taken as the nearest
    readonly property real chatScale: Math.max(40, Math.min(120, Math.round(cfg.chatTextSize / 10) * 10)) / 100
    // the senders' colours in group rooms (sender-colours.js): made from
    // the ambience's highlight, again by itself when the ambience changes
    // (monochrome: shades of the highlight only, SenderColours.shades)
    property alias monochrome: cfg.monochrome
    readonly property var monoShades: SenderColours.shades(Theme.highlightColor.r, Theme.highlightColor.g, Theme.highlightColor.b,
                                                           Theme.colorScheme === Theme.DarkOnLight)
    readonly property var senderColours: monochrome ? monoShades
                                         : SenderColours.palette(Theme.highlightColor.r, Theme.highlightColor.g, Theme.highlightColor.b,
                                                                 Theme.colorScheme === Theme.DarkOnLight)
    // the accents monochrome turns into the highlight: the green of a
    // complete check (verified, read) and the favourites' yellow star
    readonly property color okColour: monochrome ? Theme.highlightColor : Tunables.securityComplete
    readonly property string favStarColour: monochrome ? String(Theme.highlightColor) : Tunables.favStarColor
    readonly property string favSparkleColour: monochrome ? String(Theme.secondaryHighlightColor) : Tunables.favSparkleColor
    // a person's colour wherever their name shows ("" without an ID: the
    // place's own colour stays)
    // a room's page on the stack, if it is there
    function roomPageOf(roomId) {
        return pageStack.find(function (p) { return p.objectName === "room" && p.roomId === roomId })
    }
    function personColour(userId) { return SenderColours.colourOf(userId, senderColours) }
    property alias showReadBy: cfg.showReadBy
    // Read by markers (MessageDelegate, read-markers.js): oneself as the
    // pictures show one, the shown account's picture, set only when it
    // changes (accounts changes with every unread count)
    property var ownReader: ({ user_id: "", name: "", file: "", v: 0 })
    function updateOwnReader() {
        var all = rustrx.accounts
        var me = { user_id: rustrx.userId, name: "", file: "", v: 0 }
        for (var i = 0; i < all.length; i++) {
            if (all[i].shown !== true) continue
            me = { user_id: all[i].user_id || rustrx.userId, name: all[i].name || "", file: all[i].avatar || "", v: all[i].avatar_v || 0 }
            break
        }
        if (JSON.stringify(me) !== JSON.stringify(ownReader)) ownReader = me
    }
    // the others' pictures come from the emote cache by their mxc address:
    // one asked and not there yet is noted, and its arrival counts up here
    // (the rows' pictures look again; other emotes arriving do not)
    property int markerPictures
    property var markerAsked: ({})
    function markerFile(mxc) {
        var f = rustrx.emotePath(mxc)
        if (!f) markerAsked[mxc] = true
        return f
    }
    property alias highlightFavs: cfg.highlightFavs
    property alias chatEffects: cfg.chatEffects
    property alias previewLines: cfg.previewLines
    // rooms and people as two tabs, or together in one list; favourites and
    // spaces as tabs of their own, or not
    property alias separateLists: cfg.separateLists
    property alias separateFavs: cfg.separateFavs
    property alias separateSpaces: cfg.separateSpaces
    // mentions in the inbox's row over the lists (MainPage)
    property alias inboxMentions: cfg.inboxMentions
    // privacy: what others learn from us
    property alias sendReceipts: cfg.sendReceipts
    property alias readWhenShown: cfg.readWhenShown
    property alias sendTyping: cfg.sendTyping
    // the line under the message field that says the room sees you typing
    property alias typingHint: cfg.typingHint
    property alias typingIndicatorAboveInput: cfg.typingIndicatorAboveInput
    property alias showOnline: cfg.showOnline
    property alias presenceMode: cfg.presenceMode
    property alias chatDetails: cfg.chatDetails
    property alias strangerInvites: cfg.strangerInvites
    // whether a room's pictures and videos load by themselves (Settings >
    // App, "Load pictures and videos automatically"); private: a direct
    // chat or an invite-only room. info: rustrx.roomInfo's row
    function mediaLoadsIn(info) {
        if (cfg.mediaAutoload === "never") return false
        if (cfg.mediaAutoload === "private") return !!info && MediaPreviews.privateRoom(info.is_dm, info.join_rule)
        return true
    }
    // the two settings MSC4278 shares with other clients: the account data
    // of every logged-in account follows a choice made here (only a choice:
    // a value taken from the account data is not written back), and a
    // value set on another device (or by another client) becomes the app's
    property alias inviteAvatars: cfg.inviteAvatars
    function setMediaAutoload(value) {
        cfg.mediaAutoload = value
        writePreviewConfig({ media_previews: MediaPreviews.previewsOf(value) })
    }
    function setInviteAvatars(on) {
        cfg.inviteAvatars = on
        writePreviewConfig({ invite_avatars: on ? "on" : "off" })
    }
    function writePreviewConfig(parts) {
        var all = rustrx.accounts
        for (var i = 0; i < all.length; i++) {
            if (!all[i].logged_in) continue
            var cmd = { cmd: "set_media_preview_config" }
            for (var k in parts) cmd[k] = parts[k]
            rustrx.commandTo(all[i].key, cmd)
        }
    }
    Connections {
        target: rustrx
        onMediaPreviewConfig: {
            var autoload = MediaPreviews.autoloadOf(config.media_previews)
            if (autoload.length && autoload !== cfg.mediaAutoload) cfg.mediaAutoload = autoload
            var avatars = MediaPreviews.avatarsOf(config.invite_avatars)
            if (avatars !== null && avatars !== cfg.inviteAvatars) cfg.inviteAvatars = avatars
        }
    }
    // whether a room's messages show link previews (Settings > Privacy,
    // "Link previews"); a room whose encryption is not known counts as
    // encrypted
    function linkPreviewsIn(info) {
        if (cfg.linkPreviews === "everywhere") return true
        return cfg.linkPreviews === "unencrypted" && !!info && info.encrypted === false
    }
    property alias callNoticeSeen: cfg.callNoticeSeen
    // when Rustrx is closed: "push", "background" or "off"; "" until chosen
    property alias closedMode: cfg.closedMode
    property alias closedModeWithPush: cfg.closedModeWithPush
    // start in the chat that was open when the app was closed
    property alias reopenLast: cfg.reopenLast
    // the open chat, kept in dconf once route() has read the one from the
    // last run: the main page, the first page now, clears it on becoming
    // active, before the session is in
    property string lastRoom
    onLastRoomChanged: if (reopenTried) cfg.lastRoom = lastRoom
    property alias lastRoomAccount: cfg.lastRoomAccount
    property alias portraitOnly: cfg.portraitOnly

    // the choice made real; unchosen, push where a distributor is installed,
    // else the background stand-in. "Keep running in the background" chosen
    // while no distributor was there (push was not offered) counts as
    // unchosen, so Foghorn installed later takes over (the author 12-02,
    // forum: it did not); looked at again when a distributor comes or goes
    function applyClosedMode() {
        // the distributor is looked up without waiting: until it is known no
        // choice is made (an unknown one would switch push off), see below
        if (!rustrx.push.lookedUp) return
        closedModeApplied = true
        var chosen = closedMode === "background" && !closedModeWithPush ? "" : closedMode
        var m = chosen.length ? chosen : (rustrx.push.available ? "push" : "background")
        if (m === "push" && !rustrx.push.available) m = "background"
        rustrx.setPushEnabled(m === "push")
        // push paused while another app holds its name (audit 0.8.4 IPC2),
        // or while the distributor has dropped its registration and no new
        // one has come (Foghorn's author, forum 12-02): the stand-in
        // meanwhile, push stays chosen
        rustrx.background = m === "background" || (m === "push" && (rustrx.push.blocked || !rustrx.push.registered))
    }
    property bool closedModeApplied
    Connections {
        target: rustrx.push
        onChanged: if (!app.closedModeApplied && rustrx.push.lookedUp) app.applyClosedMode()
    }
    readonly property bool pushBlocked: rustrx.push.blocked
    onPushBlockedChanged: if (closedModeApplied) applyClosedMode()
    readonly property bool pushRegistered: rustrx.push.registered
    onPushRegisteredChanged: if (closedModeApplied) applyClosedMode()
    // Foghorn installed or removed while Rustrx runs
    readonly property bool pushAvailable: rustrx.push.available
    onPushAvailableChanged: if (closedModeApplied) applyClosedMode()

    // a new distributor where the one push went through is gone (audit
    // 0.8.4 IPC3): asked once per start, after the other notices, never
    // over a call; "Not now" asks again at the next start
    readonly property string distributorOffered: rustrx.push.offered
    onDistributorOfferedChanged: if (distributorOffered.length) distributorAsk.restart()
    Timer {
        id: distributorAsk
        interval: Tunables.verifyNoticeDelayMs
        onTriggered: {
            if (!rustrx.push.offered.length) return
            if (pageStack.busy || app.prototypeNoticeUp || !cfg.prototypeNoticeSeen || app.secretsNoticeUp
                    || app.call.state !== "idle"
                    || (pageStack.currentPage && pageStack.currentPage.objectName === "verifyNotice")
                    || !pageStack.find(function (p) { return p.objectName === "main" })) {
                interval = Tunables.retryIntervalMs
                restart()
                return
            }
            interval = Tunables.verifyNoticeDelayMs
            pageStack.push(Qt.resolvedUrl("pages/DistributorDialog.qml"),
                           { offered: rustrx.push.offered, before: rustrx.push.pinned })
        }
    }
    // favourites with new messages glow in the lists (highlightFavs).
    // The glow's one breath, shared by every glowing row so they breathe
    // together: three seconds. Rows on screen count themselves in
    // favGlowRows; a row coming into sight (a new unread favourite, the
    // list shown again, scrolled to) or Rustrx coming to the front starts a
    // few breaths (Tunables.favGlowBreaths), then the glow holds still at
    // favGlowRest: nothing runs per frame while no row breathes
    property int favGlowRows: 0
    // the first RoomDelegate marks perf: delegate, the others only read this
    property bool perfDelegateSeen
    property real favGlow: Tunables.favGlowRest
    readonly property bool favGlowShown: highlightFavs && favGlowRows > 0 && Qt.application.active
    property int favGlowRowsBefore
    // from none, favGlowShown starts it
    onFavGlowRowsChanged: {
        if (favGlowRowsBefore > 0 && favGlowRows > favGlowRowsBefore) breatheFavs()
        favGlowRowsBefore = favGlowRows
    }
    onFavGlowShownChanged: {
        if (favGlowShown) { breatheFavs(); return }
        favBreathe.stop()
        favGlow = Tunables.favGlowRest
    }
    // a start while breathing adds a round after the one running, unless
    // that one began only just (the rows of a list shown count in one by one)
    property bool favGlowAgain
    property real favBreatheBegan
    function breatheFavs() {
        if (!favGlowShown) return
        if (favBreathe.running) {
            if (Date.now() - favBreatheBegan > Tunables.favGlowPulseMs) favGlowAgain = true
            return
        }
        favGlowAgain = false
        favBreatheBegan = Date.now()
        favBreathe.start()
    }
    // from the rest down to the low, the breaths, up to the rest again: the
    // first and last steps are the parts of a fall and a rise below the
    // rest, so the curve is the breath's own (their time: the cube root)
    SequentialAnimation {
        id: favBreathe
        NumberAnimation {
            target: app; property: "favGlow"; to: 0
            duration: Tunables.favGlowPulseMs * Math.pow(Tunables.favGlowRest, 1 / 3)
            easing.type: Easing.OutCubic
        }
        // longer low than high: a slow rise that hurries to the peak, a quick
        // fall that lingers near the bottom
        SequentialAnimation {
            loops: Tunables.favGlowBreaths
            NumberAnimation { target: app; property: "favGlow"; from: 0; to: 1; duration: Tunables.favGlowPulseMs; easing.type: Easing.InCubic }
            NumberAnimation { target: app; property: "favGlow"; from: 1; to: 0; duration: Tunables.favGlowPulseMs; easing.type: Easing.OutCubic }
        }
        NumberAnimation {
            target: app; property: "favGlow"; from: 0; to: Tunables.favGlowRest
            duration: Tunables.favGlowPulseMs * Math.pow(Tunables.favGlowRest, 1 / 3)
            easing.type: Easing.InCubic
        }
        onStopped: if (app.favGlowAgain && app.favGlowShown) favBreatheAgain.restart()
    }
    // the next round after the stop, not inside it
    Timer { id: favBreatheAgain; interval: 0; onTriggered: app.breatheFavs() }
    // the emoji used most: Service.qml's list, which the notifications'
    // buttons use too (read again when the counts change)
    // Service's labels of an account, as bindings: the call through the
    // bridge records no dependency, so the accounts are read here
    function accountsLabel(key) { return rustrx.accounts.length < 2 ? "" : String(serviceBridge.call("accountLabel", [key]) || "") }
    function loggedInAccountLabel(key) { return rustrx.accounts.length < 2 ? "" : String(serviceBridge.call("loggedInLabel", [key]) || "") }
    property var favouriteEmoji: serviceBridge.call("favouriteEmoji")
    function countEmoji(emoji) {
        serviceBridge.call("countEmoji", [emoji])
    }
    property bool reopenTried

    // the receipt as the privacy switch has it (Service.qml, one place)
    function markRead(roomId, shown, eventId, account) {
        serviceBridge.call("markRead", [roomId, shown, eventId, account])
    }

    // an account's colour in the merged view (Tunables.accountColours)
    // (none for a row without an account: the chip stays unpainted)
    function accountColour(key) {
        if (typeof key !== "number") return "transparent"
        var c = monochrome ? monoShades : Tunables.accountColours
        return c[((key % c.length) + c.length) % c.length]
    }
    // the merged view marks rows and accounts with their colour: it is on,
    // its colours are, and there is more than one account to tell apart
    readonly property bool accountChips: rustrx.mergedView && rustrx.colourAccounts && rustrx.accounts.length > 1

    // a message to land on in the room that opens next (an inbox mention):
    // the room's page takes it once it has opened (RoomPage.landOn)
    property string jumpRoom
    property string jumpEvent
    function showEvent(account, roomId, eventId) {
        jumpRoom = roomId
        jumpEvent = eventId
        openIn(account, roomId)
    }

    // a room (or space) of the merged view: its account comes to the front
    // first, then the room opens there, as a notification's tap does it
    function openIn(account, roomId) {
        if (account === undefined || account < 0 || account === rustrx.accountKey) { showRoom(roomId); return }
        showAccount(account)
        showRoom(roomId)
    }

    // verifications that have a page, by account and flow (verifyKey)
    property var shownVerifications: ({})
    // an edit not yet saved when its room or thread was left: it comes back
    // on the next visit (this run only), by account, room and thread
    property var editDrafts: ({})
    // voice messages play at this speed (Voice.rates), the toggle on their
    // player; all of them, kept across starts (a stored value off the
    // steps is taken as the nearest)
    readonly property real voiceRate: Voice.nearestRate(cfg.voiceRate)
    // pictures and videos sent as spoilers that were tapped open, by event
    // id: they stay open when their rows come back (this run only)
    property var spoilerMediaOpen: ({})
    function editDraftKey(roomId, rootId) { return rustrx.accountKey + " " + roomId + " " + (rootId || "") }

    function route() {
        if (!rustrx.ready) return
        // a page transition in flight swallows the replace; come back to it
        if (pageStack.busy) { routeRetry.restart(); return }
        var current = pageStack.currentPage ? pageStack.currentPage.objectName : ""
        // the prototype notice is up: it is answered first, then this runs again
        if (current === "prototypeNotice" || current === "secretsNotice" || current === "verifyNotice") return
        if (rustrx.loggedIn) {
            // a QR login says it is done and waits for its Continue
            if (current === "qrLoginDone") return
            // read before the main page comes in: becoming active, it forgets the room
            var last = !reopenTried && reopenLast && lastRoomAccount === rustrx.accountKey ? cfg.lastRoom : ""
            reopenTried = true
            // what the pages said meanwhile ("" from the main page)
            cfg.lastRoom = lastRoom
            mainBeforeLogin = false
            // the login's own pages (the QR login above the login page)
            // go with it; they stayed with their last text before (jp26)
            if (current === "login" || current === "start" || pageStack.find(function (p) { return p.objectName === "login" }))
                pageStack.replaceAbove(null, Qt.resolvedUrl("pages/MainPage.qml"))
            // started by a notification's tap: its room, once the list knows it
            var asked = rustrx.takePendingRoom()
            if (asked.length) showRoom(asked)
            // started by a matrix: link or the share sheet
            var uri = rustrx.takePendingUri()
            if (uri.length) openMatrixUri(uri, true)
            var knocks = rustrx.takePendingKnocks()
            var shared = rustrx.takePendingShare()
            if (shared.files || shared.text) showShare(shared.files || [], shared.text || "")
            // nothing asked for: the chat that was open when the app was closed
            if (last.length && !asked.length && !uri.length && !knocks && !(shared.files || shared.text)) showRoom(last)
            // started by the requests' notification
            if (knocks) showKnocks()
        } else if (rustrx.restoreFailed) {
            // the session is there, its key did not come: the start page asks
            // again (at once over the main page of a start, as if it had been first)
            if (current !== "start")
                pageStack.replaceAbove(null, Qt.resolvedUrl("pages/StartPage.qml"), {},
                                       mainBeforeLogin ? PageStackAction.Immediate : PageStackAction.Animated)
            mainBeforeLogin = false
            if (rustrx.storeKeyLost) storeKeyLostNotice.restart()
        } else if (current !== "login" && !pageStack.find(function (p) { return p.objectName === "login" })) {
            // a page above the login page is part of the login (the QR
            // scanner, the QR login, the browser's wait): left alone, or a
            // state change in the middle of it threw the user out
            console.log("route: logged out on page", current, "reason", rustrx.logoutReason)
            // another account is logged in (one more is being added, or a
            // logged-out one was picked): the login page goes above the
            // list, and back leads to that account again (the author's
            // wish). With none, the login page is all there is
            // (not the main page of a start whose session did not come: that
            // is a start without a login, as from the start page)
            var main = mainBeforeLogin ? null : pageStack.find(function (p) { return p.objectName === "main" })
            mainBeforeLogin = false
            if (main && otherLoggedIn() >= 0) {
                pageStack.pop(main, PageStackAction.Immediate)
                pageStack.push(Qt.resolvedUrl("pages/LoginPage.qml"), { stacked: true })
            } else {
                pageStack.replaceAbove(null, Qt.resolvedUrl("pages/LoginPage.qml"))
            }
        }
        if (!cfg.prototypeNoticeSeen) prototypeNotice.restart()
        if (rustrx.loggedIn && rustrx.storeState === "no_secrets" && !cfg.secretsNoticeSeen) secretsNotice.restart()
    }

    Timer { id: routeRetry; interval: Tunables.retryIntervalMs; onTriggered: route() }

    // the classic call's page: shown when a call starts here or rings while
    // Rustrx is in front; it closes itself when the call ends
    // one call page: an existing one is brought back to the top rather
    // than a second pushed; and only above the room list (a call answered
    // from a notification with Rustrx closed would otherwise sit on the
    // start page, and the list never came)
    // back to the room list, once the page stack is free: a room left by
    // a remorse that ran out early, because the user swiped away from its
    // page, asked for the list mid-swipe; the stack ignored it and the
    // user stood in the room just left (the author's find)
    function backToList() {
        var main = pageStack.find(function (p) { return p.objectName === "main" })
        if (!main) return
        if (pageStack.busy) { listLater.restart(); return }
        // inside another page operation (a remorse run out by the page's
        // own going) the stack throws rather than waits: again later
        try { pageStack.pop(main) } catch (e) { listLater.restart() }
    }
    Timer { id: listLater; interval: Tunables.retryIntervalMs; onTriggered: app.backToList() }
    function showVoip() {
        if (!pageStack.find(function (p) { return p.objectName === "main" }) || pageStack.busy) {
            voipRetry.restart()
            return
        }
        var page = pageStack.find(function (p) { return p.objectName === "voipPage" })
        if (page) {
            if (pageStack.currentPage !== page) pageStack.pop(page)
            return
        }
        // updated under the running app: the call page is not opened
        // (InstallCheck.h), and its stand-in is pushed once, not at every
        // return to the front
        if (rustrx.outdated && pageStack.currentPage && pageStack.currentPage.objectName === "outdatedPage") return
        pageStack.push(Qt.resolvedUrl("pages/VoipPage.qml"), { call: app.call })
    }
    // the screen at the ear during a call on the earpiece: the call page
    // goes dark (MCE does it only for the phone app's route, see CallState)
    Loader {
        active: app.call.state !== "idle" && app.call.state !== "incoming" && !app.call.speaker
        source: "components/CallProximity.qml"
        onActiveChanged: if (!active) rustrx.setCallNear(false)
    }
    property string lastVoipState: "idle"
    // the call that runs: a native one (rustrx.rtc, NativeCall.h) while it is
    // not idle, else the classic one; both have Voip's face, so the checks
    // below and the call page take either
    readonly property var call: rustrx.rtc.state !== "idle" ? rustrx.rtc : rustrx.voip
    // the ringback while our call rings at the other end, so a call that
    // rings is heard to ring (2026-12-05: silence and a dark screen at the
    // ear looked frozen): part of the call's sound, a "phone" stream on the
    // call's route (earpiece or loudspeaker), 425 Hz for 1 s every 5 s (the
    // European ringing tone). Not ngfd's tone generator: the profile and Do
    // not disturb mute its indicator tones, a notification's sound, which
    // this is not. Not a SoundEffect either: Qt Multimedia's first sound
    // puts all the app's streams, the calls' too, in the group of its
    // resource class for as long as the app runs, "player" through 0.9.3,
    // "aliencall" in 0.9.4 and 0.9.5, "player" again since 0.9.5.1
    // (Service.qml, src/CallTone.h)
    // made only while it rings: an open "phone" stream stays in the call
    // group, paused, as long as the sound exists
    Loader {
        id: ringback
        active: app.ringingOut
        sourceComponent: CallTone {
            source: Qt.resolvedUrl("sounds/ringback.wav")
        }
    }
    readonly property bool ringingOut: app.call.state === "outgoing"
    Timer {
        interval: Tunables.ringbackCycleMs
        repeat: true
        triggeredOnStart: true
        // only once the call's route is set: a tone made before played on
        // the loudspeaker with a USB-C headset in (CallRoute::settled)
        running: app.ringingOut && ringback.status === Loader.Ready && rustrx.callRoute.settled
        onTriggered: ringback.item.play()
    }

    // "Pause music during calls" (App > General appearance & behaviour, the author's ask): other
    // apps' players pause while a call rings (as the phone app and Element
    // do) or runs, and play again after it (src/OtherPlayers). A ring that
    // makes no sound (a room whose ring is off) pauses nothing. Element
    // Call pages count from their making (with the notice before the call)
    // to their end; the end waits a moment, so answering a ring, which
    // ends the ring before the call page comes, does not play the music
    // between the two.
    property int elementCallPages: 0
    // Service's rings only through its functions and plain properties (Service.qml, isRinging)
    readonly property bool elementRinging: service.elementRinging
    readonly property bool callSounding: (app.call.state !== "idle" && !(app.call.state === "incoming" && app.call.quiet))
                                         || elementRinging || elementCallPages > 0
    readonly property bool holdMusic: cfg.pauseMusicInCalls && callSounding
    onHoldMusicChanged: {
        if (holdMusic) { musicBack.stop(); rustrx.holdOtherPlayers(true) }
        else musicBack.restart()
    }
    Timer { id: musicBack; interval: Tunables.musicBackDelayMs; onTriggered: rustrx.holdOtherPlayers(false) }
    Timer { id: voipRetry; interval: Tunables.retryIntervalMs; onTriggered: if (app.call.state !== "idle") app.showVoip() }
    Connections {
        target: rustrx.voip
        // ringing (also a ring handed over by the stand-in), or answered
        // from the notification: the page follows only when the state
        // changes: mute and the speaker change it too, and pulled a user
        // who went back to the chat onto the call again
        onChanged: {
            var s = rustrx.voip.state
            if (s === app.lastVoipState) return
            app.lastVoipState = s
            // a call in a room that does not ring comes as its notification only
            if (s === "incoming") { if (!rustrx.voip.quiet) app.ringUp(null) }
            else if (s === "connecting" || s === "connected") app.showVoip()
        }
    }

    // a native call placed or answered: its page, as a classic call's
    Connections {
        target: rustrx.rtc
        onChanged: {
            var s = rustrx.rtc.state
            if (s === app.lastRtcState) return
            app.lastRtcState = s
            if (s === "outgoing" || s === "connecting" || s === "connected") app.showVoip()
        }
    }
    property string lastRtcState: "idle"
    // "Direct Matrix call" placed its call, native or classic (Rustrx::directCall)
    Connections {
        target: rustrx
        onDirectCallPlaced: app.showVoip()
    }
    // Element Call natively in a direct chat (Element X's calls, the mirror
    // of "Direct Matrix call"); a group room's call keeps Element Call's page
    function nativeIn(roomId) {
        return rustrx.roomInfo(roomId).direct_call === true
    }
    // Answer on an Element Call ring (its notification), or the room's "in
    // a call" row: a native call (nativeIn), else Element Call's page
    function answerCall(roomId) {
        if (nativeIn(roomId)) startNativeCall(roomId, "", true)
        else startElementCall(roomId)
    }
    // A native call: in a direct chat it rings the other member; `answer`
    // takes their ring or joins the running call
    function startNativeCall(roomId, peerName, answer) {
        if (rustrx.voip.state !== "idle") return
        rustrx.startNativeCall(roomId, peerName || "", !!answer)
        showVoip()
    }

    // A call rings (a classic one, or an Element Call ring): its page full
    // screen with Answer and Decline, as the phone app's (the author's
    // spec, 2026-11-27): Rustrx comes to the front for it, and with the
    // phone locked the page goes over the lock screen in a window of its
    // own (CallWindow, Rustrx::showOverLock). A ring that came while Rustrx
    // was closed started the app with it (Rustrx::ringPosted). With "Force
    // Call UI in front" off (cfg.forceCallUi) the ring is its notification,
    // as before the full-screen ring: a classic call's page only while
    // Rustrx is in front.
    function ringUp(ring) {
        if (!cfg.forceCallUi) {
            if (!ring && Qt.application.active) showVoip()
            return
        }
        rustrx.perf("ring_page")
        // the app lock's shield would cover the ring page: the call window,
        // as over the phone's lock screen
        if (rustrx.screenLocked || app.appLocked) { showCallWindow(ring); return }
        if (!Qt.application.active) app.activate()
        if (ring) showRing(ring)
        else showVoip()
    }
    // the Element Call ring that rings now ({ account, roomId, eventId,
    // name }), from Service's rings (a classic call's has no event), or null
    function elementRing() {
        var n = serviceBridge.call("elementRingNow")
        if (!n || n.length < 4) return null
        return { account: n[0], roomId: n[1], eventId: n[2],
                 name: n[3] || rustrx.roomInfoIn(n[0], n[1]).name || "" }
    }
    // the room whose Element Call ring has its page up already
    property string ringShown
    Connections {
        target: service
        onRingingChanged: {
            var r = app.elementRing()
            if (!r) { app.ringShown = ""; return }
            // this room's call runs here already (joined, not ended): no
            // ring page over it; a page that waits behind the call notice
            // or ended under its chat lets a new ring through
            var live = app.elementCallPage && app.elementCallPage.started && !app.elementCallPage.ended
            if (CallGate.ringForOpenCall(r, live ? app.elementCallPage.roomId : "", rustrx.accountKey)) {
                serviceBridge.call("stopRinging", [r.roomId, false])
                return
            }
            if (r.roomId === app.ringShown || app.call.state !== "idle") return
            app.ringShown = r.roomId
            app.ringUp(r)
        }
    }
    function showRing(ring) {
        if (!pageStack.find(function (p) { return p.objectName === "main" }) || pageStack.busy) {
            pendingRing = ring
            ringRetry.restart()
            return
        }
        pendingRing = null
        var page = pageStack.find(function (p) { return p.objectName === "voipPage" && p.ring && p.ring.roomId === ring.roomId })
        if (page) {
            if (pageStack.currentPage !== page) pageStack.pop(page)
            return
        }
        pageStack.push(Qt.resolvedUrl("pages/VoipPage.qml"), { ring: ring })
    }
    property var pendingRing: null
    Timer {
        id: ringRetry
        interval: Tunables.retryIntervalMs
        // only while it still rings
        onTriggered: {
            var r = app.elementRing()
            if (app.pendingRing && r && r.roomId === app.pendingRing.roomId) app.showRing(r)
        }
    }
    // the call window over the lock screen, while a call rings or runs (a
    // var: the only reference to a window made without a parent)
    property var callWindow: null
    // the user sees this window: Qt counts the call window as the app's
    // too, and the chat behind the lock screen is not being read
    readonly property bool mainActive: Qt.application.active && !rustrx.screenLocked && !appLocked
                                       && !(callWindow && callWindow.active)
    Component { id: callWindowComponent; CallWindow { onDone: app.closeCallWindow() } }
    function showCallWindow(ring) {
        if (callWindow) return
        // no parent: a window with one would be its transient, and lipstick
        // would keep it with the app's window behind the lock screen
        callWindow = callWindowComponent.createObject(null, { ring: ring })
        rustrx.showOverLock(callWindow)
    }
    function closeCallWindow() {
        if (!callWindow) return
        var w = callWindow
        callWindow = null
        w.hide()
        w.destroy()
    }
    // locked while a call rings (the screen went off, the power key): its
    // page goes over the lock screen
    Connections {
        target: rustrx
        onScreenLockedChanged: {
            if (!rustrx.screenLocked || app.callWindow || !cfg.forceCallUi) return
            if (rustrx.voip.state === "incoming") { if (!rustrx.voip.quiet) app.showCallWindow(null) }
            else if (app.call.state === "idle" && app.elementRing()) app.showCallWindow(app.elementRing())
        }
    }
    // back in front (from the cover, a notification, the lock screen) while
    // a call rings or runs: its page
    Connections {
        target: Qt.application
        // (a quiet one, in a room that does not ring, keeps to its notification)
        onActiveChanged: {
            if (Qt.application.active && app.call.state !== "idle"
                    && !(app.call.state === "incoming" && app.call.quiet)) app.showVoip()
            if (Qt.application.active) showOutdated()
        }
    }
    // an update installed under the open app (InstallCheck.h): said once,
    // when it is in front; the pages of the update are not opened (the page
    // built into the binary says the same in their place)
    property bool outdatedSaid: false
    Connections {
        target: rustrx
        onOutdatedChanged: if (Qt.application.active) showOutdated()
    }
    function showOutdated() {
        if (!rustrx.outdated || outdatedSaid) return
        outdatedSaid = true
        //: notice: a new version of Rustrx was installed while this one was running (its pages say the same)
        //% "Rustrx was updated. Close it and open it again."
        Notices.show(qsTrId("rustrx-no-app-updated"), Notice.Long)
    }

    // a copied secret (the recovery key) out of the clipboard after a
    // while, unless something else was copied since; here, so it outlives
    // the page it was copied on
    function copySecret(text) {
        Clipboard.text = text
        clipboardSecret.text = text
        clipboardSecret.restart()
    }
    Timer {
        id: clipboardSecret
        property string text
        interval: Tunables.clipboardKeyMs
        onTriggered: {
            if (Clipboard.text === text) Clipboard.text = ""
            text = ""
        }
    }

    // the first start: the prototype notice (and the debug log in it), once;
    // it goes only by Agree. Above whatever route() brought in, once the
    // stack is still.
    property bool prototypeNoticeUp
    Timer {
        id: prototypeNotice
        interval: Tunables.noticeDelayMs
        onTriggered: {
            if (cfg.prototypeNoticeSeen || app.prototypeNoticeUp) return
            if (pageStack.busy) { restart(); return }
            app.prototypeNoticeUp = true
            var d = pageStack.push(Qt.resolvedUrl("pages/PrototypeNotice.qml"))
            d.accepted.connect(function () {
                cfg.prototypeNoticeSeen = true
                app.prototypeNoticeUp = false
                routeRetry.restart()
            })
        }
    }
    // logged in on a phone without sailfish-secrets: what that means, once,
    // after the prototype notice; it goes only by Agree
    property bool secretsNoticeUp
    Timer {
        id: secretsNotice
        interval: Tunables.noticeDelayMs
        onTriggered: {
            if (cfg.secretsNoticeSeen || app.secretsNoticeUp || !rustrx.loggedIn) return
            if (pageStack.busy || app.prototypeNoticeUp || !cfg.prototypeNoticeSeen) { restart(); return }
            app.secretsNoticeUp = true
            var d = pageStack.push(Qt.resolvedUrl("pages/SecretsNotice.qml"))
            d.accepted.connect(function () {
                cfg.secretsNoticeSeen = true
                app.secretsNoticeUp = false
                routeRetry.restart()
            })
        }
    }
    // a login here made this phone a new device: once its encryption state
    // has settled unverified or without the recovery key, the offer to
    // the shown account's devices besides this phone that could answer a
    // verification request (verify-way.js), -1 while not known (0.9.4,
    // F39). Asked for only once this phone is known to be unverified: that
    // state comes from the own user's key query, which brought the other
    // devices' keys too, so a device without keys in the answer has none.
    // Once by itself; again (`again`) where a way to verify is offered
    property int otherDevices: -1
    property bool otherDevicesAsked
    function askOtherDevices(again) {
        if ((otherDevicesAsked && !again) || !rustrx.loggedIn || rustrx.verificationState !== "unverified") return
        otherDevicesAsked = true
        rustrx.command({ cmd: "devices" })
    }
    Connections {
        target: rustrx
        onShownAccountChanged: {
            app.otherDevices = -1
            app.otherDevicesAsked = false
            app.askOtherDevices()
        }
        // logged out: the next login is a new device with its own others
        onStateChanged: if (!rustrx.loggedIn) {
            app.otherDevices = -1
            app.otherDevicesAsked = false
        }
        onEncryptionChanged: app.askOtherDevices()
        onDevices: app.otherDevices = VerifyWay.otherDevices(devices)
    }
    // "Verify this phone" from wherever it is offered: a request to the
    // other devices, or with none to answer it the recovery key alone, on
    // the Encryption page. The verify notice decides the same way
    function verifyWithRecoveryKey() {
        return VerifyWay.way(app.otherDevices, rustrx.recoveryState) === "recovery_key"
    }
    function verifyThisPhone() {
        if (verifyWithRecoveryKey()) {
            pageStack.push(Qt.resolvedUrl("pages/SettingsPage.qml"), { showEncryption: true })
            return
        }
        rustrx.command({ cmd: "verification_request_self" })
        pageStack.push(Qt.resolvedUrl("pages/VerificationPage.qml"), { waiting: true })
    }

    // the line about turning on key backup (backup-notice.js): the account
    // it is up for in this run, "" for none. Kept as seen the moment it comes
    // up, so it never comes back for that account in a later run; here it
    // stays until tapped or the backup is on
    property string backupNoticeAccount
    function checkBackupNotice() {
        if (!BackupNotice.due(rustrx.newLogin, rustrx.recoveryState, rustrx.userId, cfg.backupNoticeSeen)) return
        cfg.backupNoticeSeen = BackupNotice.withSeen(cfg.backupNoticeSeen, rustrx.userId)
        app.backupNoticeAccount = rustrx.userId
    }
    Connections {
        target: rustrx
        onEncryptionChanged: app.checkBackupNotice()
        onStateChanged: app.checkBackupNotice()
    }

    // verify, after the other notices and never over a call
    property bool verifyNoticeDone
    // the dev hook's stand-in for a new login
    property bool verifyNoticeTest
    Timer {
        id: verifyNotice
        interval: Tunables.verifyNoticeDelayMs
        onTriggered: {
            if (app.verifyNoticeDone || !rustrx.loggedIn || !(rustrx.newLogin || app.verifyNoticeTest)) return
            if (rustrx.verificationState !== "unverified" && rustrx.recoveryState !== "incomplete") return
            if (pageStack.busy || app.prototypeNoticeUp || !cfg.prototypeNoticeSeen || app.secretsNoticeUp
                    || (rustrx.storeState === "no_secrets" && !cfg.secretsNoticeSeen)
                    || app.call.state !== "idle"
                    || !pageStack.find(function (p) { return p.objectName === "main" })) {
                interval = Tunables.retryIntervalMs
                restart()
                return
            }
            interval = Tunables.verifyNoticeDelayMs
            app.verifyNoticeDone = true
            app.verifyNoticeTest = false
            pageStack.push(Qt.resolvedUrl("pages/VerifyNotice.qml"))
        }
    }
    // the store's key gone from Secrets with encrypted stores here (SEC3):
    // asked over the start page; "Not now" leaves it, the next start asks again
    property bool storeKeyLostUp
    Timer {
        id: storeKeyLostNotice
        interval: Tunables.noticeDelayMs
        onTriggered: {
            if (!rustrx.storeKeyLost || app.storeKeyLostUp) return
            if (pageStack.busy || app.prototypeNoticeUp || !cfg.prototypeNoticeSeen) { restart(); return }
            app.storeKeyLostUp = true
            var d = pageStack.push(Qt.resolvedUrl("pages/StoreKeyLostDialog.qml"))
            d.done.connect(function () { app.storeKeyLostUp = false })
        }
    }
    Connections {
        target: rustrx
        onStoreKeyLostChanged: if (rustrx.storeKeyLost) storeKeyLostNotice.restart()
    }
    Timer {
        id: pendingRoomRetry
        interval: Tunables.pendingRoomPollMs
        repeat: true
        property int tries
        onTriggered: {
            if (!app.pendingRoom.length || ++tries > Tunables.retryMaxTries) { stop(); tries = 0; return }
            if (!pageStack.busy) app.showRoom(app.pendingRoom, app.pendingRoomHeld)
        }
    }

    // "Today", "Yesterday", else the long local date
    function dayLabel(ms) {
        var d = new Date(ms), now = new Date()
        var day = function (x) { return x.getFullYear() * 400 + x.getMonth() * 32 + x.getDate() }
        //% "Today"
        if (day(d) === day(now)) return qsTrId("rustrx-la-today")
        now.setDate(now.getDate() - 1)
        //% "Yesterday"
        if (day(d) === day(now)) return qsTrId("rustrx-la-yesterday")
        return rustrx.formatDate(ms)
    }

    // A verification by its account and flow: two accounts on this phone
    // verifying each other share the flow's id (0.9.4 F28)
    function verifyKey(account, flowId) { return account + "/" + flowId }
    function showVerification(data) {
        var k = verifyKey(data.account, data.flow_id)
        if (shownVerifications[k]) return
        shownVerifications[k] = true
        pageStack.push(Qt.resolvedUrl("pages/VerificationPage.qml"),
                       { flowId: data.flow_id, info: data, account: data.account, replay: verificationLogs[k] || [] })
    }
    // another person's requests that wait for a tap on their notification
    // (audit NET-6), and any request to an account not shown, by verifyKey
    property var pendingVerifications: ({})
    function openPendingVerification(flowId, account) {
        var k = verifyKey(account, flowId)
        var data = pendingVerifications[k]
        if (!data) return
        // its account comes to the front first (showAccount, asked for by
        // the tap): the page once it is there (resumeVerifications)
        if (switchingAccount || account !== rustrx.accountKey) { wantedVerification = k; return }
        // one verification page at a time: the notification stays for later
        if (pageStack.find(function (p) { return p.objectName === "verification" })) return
        delete pendingVerifications[k]
        serviceBridge.call("closeVerification", [k])
        showVerification(data)
    }
    // A flow's events as they came, by verifyKey, while it runs: a page
    // opened again after an account switch takes its state from them
    property var verificationLogs: ({})
    function logVerification(kind, data) {
        var k = verifyKey(data.account, data.flow_id)
        var log = verificationLogs[k] || []
        log.push({ kind: kind, data: data })
        verificationLogs[k] = log
    }
    // a page that went with its account's switch: its flow goes on, and
    // its page comes back when that account is shown again
    property var parkedVerifications: ({})
    function parkVerification(account, flowId) {
        var k = verifyKey(account, flowId)
        delete shownVerifications[k]
        parkedVerifications[k] = true
        console.log("verification: page put aside with its account", account)
    }
    property string wantedVerification
    // after a switch: the tapped request of the account now shown, else a
    // flow of it whose page went with an earlier switch
    function resumeVerifications() {
        var account = rustrx.accountKey
        var k = wantedVerification
        wantedVerification = ""
        if (k.length && k.indexOf(account + "/") === 0 && pendingVerifications[k]) {
            openPendingVerification(pendingVerifications[k].flow_id, account)
            return
        }
        for (var p in parkedVerifications) {
            if (p.indexOf(account + "/") !== 0 || !verificationLogs[p]) continue
            delete parkedVerifications[p]
            var log = verificationLogs[p]
            showVerification(log[0].data)
            return
        }
    }
    function verificationOver(data) {
        var k = verifyKey(data.account, data.flow_id)
        delete pendingVerifications[k]
        delete parkedVerifications[k]
        delete verificationLogs[k]
        serviceBridge.call("closeVerification", [k])
    }

    Connections {
        target: rustrx
        onShowAccountRequested: app.showAccount(key)
        onStateChanged: {
            if (!rustrx.loggedIn) app.verifyNoticeDone = false
            route()
        }
        onEncryptionChanged: if (rustrx.newLogin && !app.verifyNoticeDone) verifyNotice.restart()
        onBrowserUrl: openExternal(url)
        onVerification: {
            if (data.state === "cancelled" || data.state === "done") {
                verificationOver(data)
                return
            }
            logVerification("verification", data)
            // an incoming request from one's own devices opens its page; one
            // we started has its page already. Another person's comes as a
            // notification first, and its page only on a tap (NET-6); so
            // does every request to an account not shown (0.9.4 F28)
            if (data.state === "requested" && !data.we_started) {
                if (data.self_verification && data.account === rustrx.accountKey) {
                    showVerification(data)
                } else {
                    pendingVerifications[verifyKey(data.account, data.flow_id)] = data
                    serviceBridge.call("notifyVerification", [data])
                }
            }
        }
        onSas: if (data.state !== "cancelled" && data.state !== "done") logVerification("sas", data)
        onQrVerification: if (data.state !== "cancelled" && data.state !== "done") logVerification("qr", data)
        onVerificationRequested: openPendingVerification(flowId, account)
        // restricted mode held a message ("Send again", a forward, a
        // picture): the composer's own words for it
        onSendHeldRefused: Notices.show(qsTrId("rustrx-no-send-held"))
        onErrorOccurred: {
            // a chat asked for by a link that could not be made: no later
            // room may open in its place
            if (cmd === "create_dm") { pendingDm = false; pendingDmText = "" }
            // the pages that sent these show their errors in place: settings
            // (recovery), keys, message source, devices, the login's server
            if (["recovery_recover", "recovery_enable", "recovery_reset", "identity_reset",
                 "export_keys", "import_keys", "export_chat_full", "export_and_wipe", "event_source", "edit_history", "devices", "probe_server",
                 "join_by_id_or_alias", "knock", "knock_withdraw", "room_preview", "search_rooms",
                 // who reacted: the ids stand in for the names
                 "member_names",
                 // what the pages ask for themselves: without it a row stays away
                 "own_room_profile", "get_auto_delete", "get_auto_save", "account_options",
                 // a presence a server does not give: the page shows none;
                 // nor the rooms one shares with someone
                 "get_presence", "shared_rooms", "invite_rules",
                 // choice boxes that go back and say why (ChoiceBox.revert)
                 "set_join_rule", "set_history_visibility", "set_notification_mode", "set_level",
                 "set_user_level", "set_default_notification_mode",
                 // the confirm view says it in place
                 "forward",
                 // a session the store's key did not come for: the start page
                 // says it in place (the core's "locked or unreachable" read
                 // as "The server could not be reached", 0.9.4)
                 "restore",
                 // the camera says it and looks on; the verification page drops
                 // its "Show my code"; the room details leave the trust line out
                 "verification_scan_qr", "verification_show_qr", "room_trust"].indexOf(cmd) >= 0) return
            // receipts go out while reading and are tried again in the core:
            // a weak network is no news to the reader
            if (cmd === "mark_read") return
            // a command this core does not know: an update installed under
            // the running app, said by the notice below (Rustrx.cpp)
            if (rustrx.outdated && String(message).indexOf("unknown variant ") === 0) return
            // in words, in the error look; the core's own text stays in the
            // log (0.8 audit, item 5), written there by the core; here only
            // the command (the text can name a file)
            console.log("error:", cmd)
            errorNotice.show(friendlyError(cmd, message))
        }
        // a tapped notification: bring the window up and show the room
        // (on a cold start route() has taken it already)
        onOpenRoomRequested: {
            if (!rustrx.takePendingRoom().length) return
            app.activate()
            serviceBridge.call("closeNotification", [rustrx.accountKey, roomId])
            app.showRoom(roomId)
            // Answer on a call while its room is open already: join now
            // (a room opened anew starts it itself, RoomPage)
            if (rustrx.openRoomId === roomId && rustrx.takePendingCall() === roomId)
                app.answerCall(roomId)
        }
        //: a call was started where only moderators could take part; the starter could change that
        //% "Everyone in this room can now take part in calls"
        onCallsAllowed: Notices.show(qsTrId("rustrx-no-calls-allowed"), Notice.Long)
        // a call start where members may not take part and we may change
        // that: asked first, nothing changed or started yet
        onCallsClosed: pageStack.push(Qt.resolvedUrl("pages/CallsClosedDialog.qml"), { roomId: roomId, ownBlocked: ownBlocked })
        // the requests' notification tapped
        onKnocksRequested: if (rustrx.takePendingKnocks()) { app.activate(); app.showKnocks() }
        onMatrixUriRequested: if (rustrx.takePendingUri().length) { app.activate(); app.openMatrixUri(uri, true) }
        onShareRequested: {
            var shared = rustrx.takePendingShare()
            if (shared.files || shared.text) { app.activate(); app.showShare(files, text) }
        }
    }

    // the core's command, as the user knows the action; "" for the rare ones
    function actionLabel(cmd) {
        switch (cmd) {
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Sending"
        case "send_text": case "send_file": case "send_gallery": case "send_sticker": case "retry_send": return qsTrId("rustrx-la-act-send")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Changing your name"
        case "set_display_name": case "set_own_room_name": return qsTrId("rustrx-la-act-name")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Reacting"
        case "react": return qsTrId("rustrx-la-act-react")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Removing the message"
        case "redact": return qsTrId("rustrx-la-act-redact")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Editing"
        case "edit": return qsTrId("rustrx-la-act-edit")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Joining the room"
        case "join_by_id_or_alias": case "join_room": return qsTrId("rustrx-la-act-join")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Starting the chat"
        case "create_dm": return qsTrId("rustrx-la-act-dm")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Creating the room"
        case "create_room": return qsTrId("rustrx-la-act-create-room")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Leaving the room"
        case "leave_room": return qsTrId("rustrx-la-act-leave")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in: Decline and block on an invitation
        //% "Declining the invitation"
        case "decline_and_block": return qsTrId("rustrx-la-act-decline-block")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in
        //% "Changing the password"
        case "change_password": return qsTrId("rustrx-la-act-password")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in
        //% "Deactivating the account"
        case "deactivate_account": return qsTrId("rustrx-la-act-deactivate")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Inviting"
        case "invite": return qsTrId("rustrx-la-act-invite")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Changing the room"
        case "set_room_name": case "set_room_topic": return qsTrId("rustrx-la-act-room")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." Favs is a name in Rustrx: keep it untranslated (the main tab bar's width depends on it). Favs is the app's one name for favourite rooms (the tab's name)
        //% "Changing Favs"
        case "set_favourite": case "set_low_priority": return qsTrId("rustrx-la-act-fav")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." a room's own tags (Room settings > Tags) being put on or taken off
        //% "Changing tags"
        case "set_room_tag": return qsTrId("rustrx-la-act-tags")
        case "set_notification_mode": case "set_default_notification_mode": case "set_push_rule": case "add_keyword":
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Changing notifications"
        case "remove_keyword": return qsTrId("rustrx-la-act-notify")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Voting"
        case "poll_vote": return qsTrId("rustrx-la-act-vote")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in: starting a live location share
        //% "Sharing your live location"
        case "live_location_start": return qsTrId("rustrx-la-act-live-start")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in: ending a live location share
        //% "Stopping your live location"
        case "live_location_stop": return qsTrId("rustrx-la-act-live-stop")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Searching"
        case "search": return qsTrId("rustrx-la-act-search")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Loading older messages"
        case "paginate_back": case "search_back": return qsTrId("rustrx-la-act-older")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (a chat shown at a date)
        //% "Loading newer messages"
        case "paginate_forward": return qsTrId("rustrx-la-act-newer")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (Jump to a date)
        //% "Looking up the date"
        case "event_at_time": return qsTrId("rustrx-la-act-date")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (Settings, Left rooms)
        //% "Loading the left rooms"
        case "left_rooms": return qsTrId("rustrx-la-act-left-rooms")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (a left room's Forget)
        //% "Forgetting the room"
        case "forget_room": return qsTrId("rustrx-la-act-forget")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (Left rooms, Forget all)
        //% "Forgetting the rooms"
        case "forget_rooms": return qsTrId("rustrx-la-act-forget-all")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Loading the picture"
        case "get_media": case "export_media": case "place_saved": return qsTrId("rustrx-la-act-media")
        // the pages that show their errors in place, through friendlyError
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Loading the message source"
        case "event_source": return qsTrId("rustrx-la-act-source")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Loading the edit history"
        case "edit_history": return qsTrId("rustrx-la-act-edit-history")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Exporting the chat"
        case "export_chat": case "export_chat_full": return qsTrId("rustrx-la-act-export-chat")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Asking to join"
        case "knock": return qsTrId("rustrx-la-act-knock")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (the join page's Withdraw request)
        //% "Withdrawing the request"
        case "knock_withdraw": return qsTrId("rustrx-la-act-knock-withdraw")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Looking up the room"
        case "room_preview": return qsTrId("rustrx-la-act-preview")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Searching for rooms"
        case "search_rooms": return qsTrId("rustrx-la-act-search-rooms")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Saving the keys"
        case "export_keys": case "export_and_wipe": return qsTrId("rustrx-la-act-export-keys")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Reading the keys"
        case "import_keys": return qsTrId("rustrx-la-act-import-keys")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Restoring with the recovery key"
        case "recovery_recover": return qsTrId("rustrx-la-act-recover")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Turning on the backup"
        case "recovery_enable": return qsTrId("rustrx-la-act-recovery-on")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Making a new recovery key"
        case "recovery_reset": case "identity_reset": return qsTrId("rustrx-la-act-recovery-reset")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Loading the devices"
        case "devices": return qsTrId("rustrx-la-act-devices")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Renaming the device"
        case "rename_device": return qsTrId("rustrx-la-act-rename-device")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Removing the device"
        case "delete_device": return qsTrId("rustrx-la-act-remove-device")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (Devices, Remove all other devices)
        //% "Removing the other devices"
        case "delete_other_devices": return qsTrId("rustrx-la-act-remove-other-devices")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (a person's page, a device's Verify)
        //% "Verifying the device"
        case "verify_device": return qsTrId("rustrx-la-act-verify-device")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (Room info, New room key)
        //% "Making a new room key"
        case "discard_room_key": return qsTrId("rustrx-la-act-discard-room-key")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (a person's device, Block or Unblock)
        //% "Changing the device's trust"
        case "set_device_blocked": return qsTrId("rustrx-la-act-block-device")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (Settings, Share my time zone)
        //% "Sharing your time zone"
        case "set_time_zone": return qsTrId("rustrx-la-act-time-zone")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (your own QR code)
        //% "Making your QR code"
        case "own_qr": return qsTrId("rustrx-la-act-own-qr")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Marking as unread"
        case "mark_unread": return qsTrId("rustrx-la-act-mark-unread")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Checking the server"
        case "probe_server": return qsTrId("rustrx-la-act-probe")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Reporting"
        case "report": case "report_room": case "report_user": return qsTrId("rustrx-la-act-report")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Pinning"
        case "pin": return qsTrId("rustrx-la-act-pin")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Changing the picture"
        case "set_room_avatar": case "set_own_avatar": case "set_own_room_avatar": return qsTrId("rustrx-la-act-avatar")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Removing them"
        case "kick": return qsTrId("rustrx-la-act-kick")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Banning"
        case "ban": case "space_ban": return qsTrId("rustrx-la-act-ban")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Lifting the ban"
        case "unban": return qsTrId("rustrx-la-act-unban")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work."
        //% "Changing the room's settings"
        case "set_join_rule": case "set_history_visibility": case "set_guest_access": case "enable_encryption": case "set_auto_delete": case "set_auto_save":
        case "set_directory_visibility": case "set_user_level": case "set_level": case "set_server_acl":
        case "set_aliases": case "add_alias": case "remove_alias": case "set_room_ring": case "set_is_direct": return qsTrId("rustrx-la-act-settings")
        //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in (Settings > Privacy, Block all invitations)
        //% "Changing the invitation rule"
        case "set_invite_rules": return qsTrId("rustrx-la-act-invite-rules")
        default: return ""
        }
    }

    // A login's error for its page: the refusals the core leaves to the UI
    // to word (detail.reason, 0.8.4 audit), else the core's text as before
    function loginErrorText(message, detail) {
        var d = detail || {}
        // a server reached over plain http away from the phone and the
        // home network (NET-3)
        //: %1 the server, like matrix.example.org
        //% "%1 answers only over plain http, so your password would travel unprotected. Rustrx needs https for it."
        if (d.reason === "insecure_http") return qsTrId("rustrx-la-login-insecure-http").arg(d.server || "")
        // the browser came back logged in as someone else (NET-7)
        //: %1 the account the browser logged in, %2 the Matrix ID typed
        //% "The browser logged in %1, not %2. That login was undone, try again."
        if (d.reason === "other_account") return qsTrId("rustrx-la-login-other-account").arg(d.got || "").arg(d.wanted || "")
        // the loopback answered with an error, whose text another app can
        // choose; the core logs it (NET-10)
        //: Login page, red, when the browser login ended with an error (another app can cause it)
        //% "The login in the browser was interrupted. Please try again."
        if (d.reason === "login_interrupted") return qsTrId("rustrx-la-login-interrupted")
        // the server refused the password (M_FORBIDDEN; 0.9.4 F5)
        //: Login page, red, when the server refused the user name or the password
        //% "The user name or the password is not right."
        if (d.reason === "wrong_password") return qsTrId("rustrx-la-login-wrong-password")
        // the user's own Cancel on the account service's page: nothing to
        // show, the login page stays as it was (0.9.4 C3)
        if (d.reason === "browser_cancelled") return ""
        return message
    }

    // The page the browser shows once a browser login came back to Rustrx
    // (0.9.4 C2; the core shows it on its loopback, the same page for every
    // answer, since it is served before the answer is read)
    function loginDonePage() {
        //: The plain page the browser shows at the end of a login or sign-up in the browser, while Rustrx comes back to the front
        //% "Rustrx is back in front; you can close this page."
        return qsTrId("rustrx-la-login-done-page")
    }

    // A core error as one short, plain sentence: the one helper for every
    // error a user sees (0.8 audit, item 5). Built from the join page's
    // mapping plus the common cases; anything else is "<what was tried>
    // did not work." with the server's reason last. Pages show its result
    // in the error colour (Note kind "error"); the raw text goes to the log.
    function friendlyError(cmd, message) {
        var m = String(message || "")
        var own = rustrx.userId.indexOf(":") > 0 ? rustrx.userId.slice(rustrx.userId.indexOf(":") + 1) : ""
        var joining = ["join_by_id_or_alias", "join_room", "knock", "room_preview"].indexOf(cmd) >= 0
        var what = actionLabel(cmd)
        // the debug log's post (LogPost): its join says it as a join does,
        // its upload as a send
        if (cmd === "post_log") {
            joining = /^joining: /.test(m)
            m = m.replace(/^(joining|upload): /, "")
            //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in: the join before the debug log is posted
            //% "Joining the Rustrx testing room"
            what = joining ? qsTrId("rustrx-la-act-join-testing")
            //: Inserted into rustrx-no-err-lead ("%1 did not work."), e.g. "Sending did not work." what was tried, in an error's lead-in
            //% "Posting the debug log"
                           : qsTrId("rustrx-la-act-post-log")
        }
        //: lead-in of an error, %1 what was tried ("Sending", "Joining the room")
        //% "%1 did not work."
        var lead = what.length ? qsTrId("rustrx-no-err-lead").arg(what)
        //: lead-in of an error for an action without its own name
        //% "That did not work."
                               : qsTrId("rustrx-no-err-lead-any")
        // the testing room could not be joined: its own words, not the join
        // page's ("No room or space has this address…" made no sense here)
        if (cmd === "post_log" && joining)
            //: after "Joining the Rustrx testing room did not work."
            //% "The room could not be reached. Try again later, or use Share another way."
            return lead + " " + qsTrId("rustrx-no-err-testing-room")
        // a send the server refused as too large, dropped from the queue so
        // nothing after it waits (the core's send_too_large)
        if (cmd === "send_too_large") return qsTrId("rustrx-la-not-sent-too-large")
        // a send whose key requests got no answer (the core's send_encryption)
        if (cmd === "send_encryption") return qsTrId("rustrx-la-not-sent-encryption")
        // no failure of the send: the original goes instead (Media.cpp shrinkVideo)
        //% "The video could not be made smaller. It is sent as it is."
        if (/could not be made smaller/.test(m)) return qsTrId("rustrx-no-err-video-smaller")
        // a picture kept back because nothing on the phone can take its
        // metadata out (Media.cpp: HEIC, AVIF)
        //: Leave out when sending and Nothing are the setting's words in Settings > Privacy
        //% "The picture was not sent: Rustrx cannot take the location and camera data out of this kind of picture (HEIC, for example). To send it as it is, set Leave out when sending to Nothing (Settings, Privacy)."
        if (/picture's metadata could not be removed/.test(m)) return qsTrId("rustrx-no-err-picture-metadata")
        // the join page's sentences (JoinPage.problemText before)
        //: %1 the own homeserver, like tchncs.de
        //% "The moderators of this room do not let people from your server (%1) in."
        if (/server is banned/i.test(m)) return qsTrId("rustrx-la-join-server-banned").arg(own)
        //% "You are banned from this room."
        if (/banned/i.test(m)) return qsTrId("rustrx-no-err-banned")
        //% "Only invited people can join. Ask someone inside for an invitation."
        if (/not invited|invite only|invite-only/i.test(m)) return qsTrId("rustrx-la-preview-invite-only")
        // the core's lookup failed: the room's server cannot be reached from
        // the user's (no federation there, or a server that is down)
        if (/could not be looked up/i.test(m) && /federation|502|bad gateway|unreachable|connect/i.test(m)) {
            var addr = (/^(\S+) could not be looked up/.exec(m) || ["", ""])[1]
            //: %1 the own homeserver, %2 the room's server, like matrix.org
            //% "Your server (%1) cannot reach %2, so it cannot look up or join rooms there. Some servers do not connect to other servers at all."
            return qsTrId("rustrx-la-join-unreachable").arg(own).arg(addr.split(":").slice(1).join(":") || "?")
        }
        // a room whose power levels keep members from sharing a live location:
        // the core's own check (location.rs LIVE_NOT_ALLOWED), or the
        // server's refusal of the beacon_info state event
        //: after "Sharing your live location did not work."
        //% "This room does not let you share a live location."
        if (cmd === "live_location_start" && /live location: not allowed|M_FORBIDDEN|forbidden|\b403\b/i.test(m))
            return lead + " " + qsTrId("rustrx-no-err-live-not-allowed")
        // the common cases, for every command
        //% "The server could not be reached. Check the network and try again."
        if (/timed? ?out|timeout|network|offline|dns|error sending request|connection (refused|reset|closed)|failed to connect|unreachable/i.test(m))
            return lead + " " + qsTrId("rustrx-no-err-network")
        //% "The server asks to slow down. Wait a moment and try again."
        if (/M_LIMIT_EXCEEDED|rate.?limit|too many requests|\b429\b/i.test(m))
            return lead + " " + qsTrId("rustrx-no-err-rate")
        //% "The server has ended this login. Log in again."
        if (/M_UNKNOWN_TOKEN|unknown token|not logged in/i.test(m))
            return lead + " " + qsTrId("rustrx-no-err-token")
        //% "The file is too large for the server."
        if (/M_TOO_LARGE|too large|\b413\b/i.test(m))
            return lead + " " + qsTrId("rustrx-no-err-too-large")
        if (joining) {
            //% "No room or space has this address. Check it, or type part of its name to search."
            if (/not found|unknown room|M_NOT_FOUND|no known servers|room alias/i.test(m)) return qsTrId("rustrx-la-join-not-found")
            //% "That is no address yet. Type part of the name to search, or the full address, like #room:server."
            if (/sigil|invalid|not a valid/i.test(m)) return qsTrId("rustrx-la-join-not-address")
            //% "The server would not let you in: %1"
            if (/forbidden/i.test(m)) return qsTrId("rustrx-la-join-forbidden").arg(m.replace(/^.*\]\s*/, ""))
            //% "Could not join: %1"
            return qsTrId("rustrx-la-join-failed").arg(m)
        }
        // the core's word for a wrong password (change_password, deactivate_account)
        //: after "Changing the password did not work." or "Deactivating the account did not work."
        //% "The password is not right."
        if (/password was not accepted/.test(m)) return lead + " " + qsTrId("rustrx-no-err-password")
        // back from the server's sign-in page without finishing it (DeviceList)
        //% "The sign-in page in the browser was not finished. Tap Remove to try again."
        if (/sign-in page was not finished/.test(m)) return lead + " " + qsTrId("rustrx-no-err-sign-in-page")
        //% "You are not allowed to do that here."
        if (/M_FORBIDDEN|forbidden|\b403\b/i.test(m)) return lead + " " + qsTrId("rustrx-no-err-forbidden")
        //% "It is no longer there."
        if (/M_NOT_FOUND|not found|\b404\b|not in timeline|unknown room|no media/i.test(m))
            return lead + " " + qsTrId("rustrx-no-err-not-found")
        // the innermost cause of the chain ("a: b: c"), as the server said it
        var parts = m.split(": ")
        var reason = parts[parts.length - 1].replace(/^.*\]\s*/, "")
        if (reason.length < 3) reason = m
        if (reason.length > Tunables.errorReasonChars) reason = reason.slice(0, Tunables.errorReasonChars) + "…"
        return reason.length ? lead + " " + reason : lead
    }

    // matrix:r/alias:server, matrix:roomid/id:server, matrix:u/user:server
    // (MSC2312) and https://matrix.to/#/<id or alias>; false when it is neither.
    // From another app (outside): a room not joined is looked up only at
    // the join page's Look up, as the lookup tells the room's server, and a
    // joined one sends no read receipt before the first touch (IPC7)
    function openMatrixUri(uri, outside) {
        var id = ""
        var m = /^matrix:(r|roomid|u)\/([^?#]+)/.exec(uri)
        if (m) {
            id = (m[1] === "r" ? "#" : m[1] === "u" ? "@" : "!") + decodeURIComponent(m[2].split("/")[0])
        } else {
            m = /^https?:\/\/(?:www\.)?matrix\.to\/#\/([^?]+)/.exec(uri)
            if (!m) return false
            id = decodeURIComponent(m[1].split("/")[0])
        }
        if (!rustrx.loggedIn) return true
        // the servers that know the room ("via"), for one on another server
        var via = []
        var q = uri.indexOf("?")
        if (q >= 0) {
            var params = uri.slice(q + 1).split("&")
            for (var i = 0; i < params.length; i++) {
                var kv = params[i].split("=")
                if (kv[0] === "via" && kv[1]) via.push(decodeURIComponent(kv[1]))
            }
        }
        if (id.charAt(0) === "@") {
            // a link must not start a chat (and tell them our id) by itself
            var d = pageStack.push(Qt.resolvedUrl("pages/StartChatDialog.qml"), { userId: id })
            d.accepted.connect(function () {
                app.pendingDm = true
                rustrx.command({ cmd: "create_dm", user_id: id, encrypted: d.encrypted })
            })
        } else if (id.charAt(0) === "!" && rustrx.roomInfo(id).name && rustrx.roomInfo(id).state === "joined") {
            if (rustrx.roomInfo(id).is_space)
                pageStack.push(Qt.resolvedUrl("pages/SpacePage.qml"), { spaceId: id, spaceName: rustrx.roomInfo(id).name })
            else
                showRoom(id, outside === true)
        } else {
            // an alias, or a room or space we are not in: what it is first,
            // then join or ask to join
            pageStack.push(Qt.resolvedUrl("pages/JoinPage.qml"), { address: id, via: via, lookFirst: outside === true })
        }
        return true
    }
    // a direct chat asked for by a matrix:u/ link: shown once it is there
    property bool pendingDm
    // the text of "/msg @name:server text" (Composer.runCommand): in the
    // chat's field once it is there, after a draft it already had
    property string pendingDmText
    Connections {
        target: rustrx
        onJoined: if (app.pendingDm) { app.pendingDm = false; app.pendingDmText = ""; app.showRoom(roomId) }
        onDmReady: {
            if (!app.pendingDm) return
            app.pendingDm = false
            if (app.pendingDmText.length) {
                var before = rustrx.draft(roomId, "")
                rustrx.setDraft(roomId, before.length ? before + "\n" + app.pendingDmText : app.pendingDmText, "")
                app.pendingDmText = ""
            }
            app.showRoom(roomId)
        }
    }

    // a page transition in flight (the main page coming in on a cold
    // start) refuses the push: keep the share and try again
    property var pendingShare: null
    function showShare(files, text) {
        if (!rustrx.loggedIn) return
        if (pageStack.busy || !pageStack.find(function (p) { return p.objectName === "main" })) {
            pendingShare = { files: files, text: text }
            shareRetry.restart()
            return
        }
        pendingShare = null
        pageStack.push(Qt.resolvedUrl("pages/SharePage.qml"), { files: files, text: text })
    }
    Timer {
        id: shareRetry
        interval: Tunables.retryIntervalMs
        repeat: true
        property int tries
        onTriggered: {
            if (!app.pendingShare || ++tries > Tunables.retryMaxTries) { stop(); tries = 0; return }
            app.showShare(app.pendingShare.files, app.pendingShare.text)
        }
    }

    // a message's link whose text reads as an address of another host
    // (hosts: TimelineModel.linkHosts): the dialog names both, and the link
    // opens once it has closed with Open (audit UC8)
    function openLinkAsked(link, hosts) {
        if (!hosts || !hosts.goes) { openLink(link); return }
        var d = pageStack.push(Qt.resolvedUrl("pages/LinkCheckDialog.qml"), { shownHost: hosts.shown, goesHost: hosts.goes })
        var opened = false
        d.statusChanged.connect(function () {
            if (opened || d.status !== PageStatus.Inactive || d.result !== DialogResult.Accepted) return
            opened = true
            openLink(link)
        })
    }

    // a link tapped inside the app: Matrix links stay here, the rest goes out
    function openLink(link) {
        // a covered spoiler in a quote: it shows only in its own message
        if (link === "rustrx:spoiler") return
        if (!openMatrixUri(link)) openExternal(link)
    }

    // Everything that leaves the app for another one goes through here. Links
    // come from other people's messages and servers: only web, mail and map
    // links are handed on, never file:, data: or anything a handler might
    // act on without asking.
    // A received file, saved (the chat's rows, Media and files; into the
    // folder for its kind, src/SaveFolder.h) opens in the app its type
    // belongs to; its name came from the sender, so the path is encoded
    // piece by piece (a "#" or "?" in it opened another file). Only the
    // kinds whose name and bytes agree are opened (rustrx.mayOpen, audit
    // UC5); any other stays in Downloads. When no app takes it, where it
    // was saved is said instead of nothing
    function openSavedFile(path) {
        if (!rustrx.mayOpen(path)) {
            //: %1 where the file was saved
            //% "Saved to %1. Open it from there yourself if you trust it."
            Notices.show(qsTrId("rustrx-no-saved-not-opened").arg(path))
            return
        }
        if (!Qt.openUrlExternally("file://" + path.split("/").map(encodeURIComponent).join("/")))
            Notices.show(qsTrId("rustrx-no-saved").arg(path))
    }

    function openExternal(url) {
        var scheme = (/^([a-z][a-z0-9+.-]*):/i.exec(String(url)) || ["", ""])[1].toLowerCase()
        if (["https", "http", "mailto", "geo"].indexOf(scheme) >= 0) {
            Qt.openUrlExternally(url)
            return true
        }
        console.log("openExternal: not opened, scheme", scheme)
        //: %1 the part of a link before the colon, e.g. "file"
        //% "Not opened: %1 links are not handed on"
        Notices.show(qsTrId("rustrx-no-link-refused").arg(scheme || "?"))
        return false
    }

    // a room asked for before the main page is up (the app started from a notification)
    property string pendingRoom
    // and whether it came by another app's link: its receipt waits for a touch (IPC7)
    property bool pendingRoomHeld
    // a call's page, wherever the call was started (the room's page, a dev
    // command); and the dev commands meant for the UI (Rustrx::dev)
    Connections {
        target: rustrx
        // the first call: where calls go, once (CallNotice), then the call
        onCallUrl: {
            // a start that did not come through startElementCall (the dev
            // hook): the same gate, after the fact
            if (CallGate.elementCallStep(rustrx.roomInfo(roomId), app.callEngineNext153(), "", roomId) === "addon") {
                rustrx.command({ cmd: "call_end" })
                pageStack.push(Qt.resolvedUrl("pages/CallAddonDialog.qml"))
                return
            }
            // joined while this room's ring page is in front (from the
            // room's line, or the dev hook): the call takes its place, which
            // would otherwise stay under the call and show again after it
            // (C2, 12-05)
            var top = pageStack.currentPage
            if (cfg.callNoticeSeen && top && top.objectName === "voipPage" && top.ring && top.ring.roomId === roomId)
                pageStack.replace(app.callPage(), { roomId: roomId, url: url })
            else if (cfg.callNoticeSeen)
                pageStack.push(app.callPage(), { roomId: roomId, url: url })
            else
                pageStack.push(Qt.resolvedUrl("pages/CallNotice.qml"), { roomId: roomId, url: url, callPage: app.callPage() })
        }
        onDevUi: {
            if (request.ui === "activate") {
                app.activate()
            } else if (request.ui === "open_room") {
                app.activate()
                app.showRoom(request.room_id)
            } else if (request.ui === "settings") {
                // Settings, on a tab by its kind ("account", "privacy", "app", "about")
                app.activate()
                pageStack.push(Qt.resolvedUrl("pages/SettingsPage.qml"), { startTab: request.tab || "" })
            } else if (request.ui === "message_search") {
                // TEST ONLY: the search across rooms with a term; "open": the
                // result at that row is opened once every answer is in
                app.activate()
                pageStack.push(Qt.resolvedUrl("pages/MessageSearchPage.qml"),
                               { typed: request.term || "", openWhenDone: request.open === undefined ? -1 : request.open })
            } else if (request.ui === "room_search") {
                // TEST ONLY: the room, then its own search with a term
                app.activate()
                app.showRoom(request.room_id)
                devRoomSearch.roomId = request.room_id
                devRoomSearch.term = request.term || ""
                devRoomSearch.until = request.until || 0
                devRoomSearch.restart()
            } else if (request.ui === "show_event") {
                // TEST ONLY: what a tap on an inbox mention does (app.showEvent),
                // for the result at row "open" of the search across rooms on the stack
                app.activate()
                var found = pageStack.find(function (p) { return p.objectName === "messageSearch" })
                var hit = found ? found.hitAt(request.open || 0) : null
                if (hit) app.showEvent(hit.account, hit.room_id, hit.event_id)
            } else if (request.ui === "join_page") {
                // TEST ONLY: the join page searching "term" (blank: the
                // directories' biggest rooms)
                app.activate()
                var joinPage = pageStack.push(Qt.resolvedUrl("pages/JoinPage.qml"), { term: request.term || "" })
                // a push during a page transition gives no page (Silica)
                if (joinPage && request.server) joinPage.chooseDirectory(request.server)
            } else if (request.ui === "room_info") {
                app.activate()
                pageStack.push(Qt.resolvedUrl("pages/RoomInfoPage.qml"), { roomId: request.room_id })
            } else if (request.ui === "crypto_page") {
                // TEST ONLY (0.9.1): one of the pages of the encryption,
                // account and notification items, for a look on the phone;
                // "jump": a settings item by file and key, as the search does
                app.activate()
                var cp = { user: "pages/UserPage.qml", devices: "pages/settings/DevicesPage.qml",
                           own_qr: "pages/OwnQrPage.qml", scan: "pages/QrScanPage.qml",
                           search: "pages/SearchPage.qml", members: "pages/MembersPage.qml",
                           // 0.9.3: the rooms, accounts and notification pages
                           push_rules: "pages/settings/PushRulesPage.qml", check_notifications: "pages/settings/NotificationCheckPage.qml",
                           hidden_lists: "pages/settings/HiddenListsPage.qml", join_allow: "pages/JoinAllowPage.qml",
                           space_levels: "pages/SpaceLevelsDialog.qml", permissions: "pages/RoomPermissionsPage.qml",
                           register: "pages/RegisterPage.qml", reset_password: "pages/ResetPasswordPage.qml" }
                if (request.page === "jump") {
                    var sp = pageStack.push(Qt.resolvedUrl("pages/SettingsPage.qml"))
                    if (sp) sp.jumpTo(request.file, request.key)
                } else if (request.page === "remove_others") {
                    // the Devices page's pulley entry, as if pressed
                    if (pageStack.currentPage && pageStack.currentPage.removeOthers) pageStack.currentPage.removeOthers()
                } else if (cp[request.page]) {
                    pageStack.push(Qt.resolvedUrl(cp[request.page]), request.props || {})
                }
            } else if (request.ui === "room_tags") {
                // TEST ONLY: a room's Tags page; with "term" that tag put on,
                // or taken off with "on": false
                app.activate()
                var tagsPage = pageStack.push(Qt.resolvedUrl("pages/RoomTagsPage.qml"), { roomId: request.room_id })
                if (tagsPage && request.term) tagsPage.setTag(request.term, request.on !== false)
            } else if (request.ui === "tag_filter") {
                // TEST ONLY: the filter by tag's page; with "term" the filter
                // set ("" ends it) and the main page's filter menu open
                app.activate()
                if (request.term === undefined) {
                    pageStack.push(Qt.resolvedUrl("pages/TagFilterPage.qml"))
                } else {
                    rustrx.tagFilter = request.term
                    var main = pageStack.find(function (p) { return p.objectName === "main" })
                    if (main) { pageStack.pop(main, PageStackAction.Immediate); main.sortOpen = true }
                }
            } else if (request.ui === "export_chat") {
                // TEST ONLY: the room's Export chat page, started as its
                // button starts it; "on": false without the pictures and files
                app.activate()
                var exportPage = pageStack.push(Qt.resolvedUrl("pages/ExportChatPage.qml"),
                                                { roomId: request.room_id, roomName: rustrx.roomInfo(request.room_id).name || "" })
                if (exportPage) { exportPage.withMediaChecked = request.on !== false; exportPage.start() }
            } else if (request.ui === "live_location") {
                // TEST ONLY: the room's live location page; with "minutes"
                // the share starts as its Share button starts it
                app.activate()
                app.showRoom(request.room_id)
                devLive.roomId = request.room_id
                devLive.minutes = request.minutes || 0
                devLive.restart()
            } else if (request.ui === "live_stop") {
                // TEST ONLY: Stop, as the page's button; with "room_id" the
                // stop of the shown account's share there, one an earlier run
                // left on too, as its banner sends it
                if (request.room_id) rustrx.commandTo(rustrx.accountKey, { cmd: "live_location_stop", room_id: request.room_id })
                else app.liveShare.stop()
            } else if (request.ui === "new_media") {
                // TEST ONLY: "confirm" taps the open room's pill for the new
                // photo (its confirmation page); "more" its "Add more"; "add"
                // queues "file" there as a pick from "Add more" does. Nothing
                // is sent
                if (request.page === "confirm") {
                    var room = pageStack.find(function (p) { return p.objectName === "room" })
                    if (room && room.composer) room.composer.openNewMedia()
                } else if (request.page === "more") {
                    if (pageStack.currentPage.addMoreNow) pageStack.currentPage.addMoreNow()
                } else if (request.page === "add" && request.file) {
                    var confirm = pageStack.currentPage
                    if (confirm && confirm.files !== undefined) {
                        var queued = []
                        for (var q = 0; q < confirm.files.length; q++) queued.push(String(confirm.files[q]))
                        if (queued.indexOf(request.file) < 0) queued.push(request.file)
                        confirm.files = queued
                        confirm.added = true
                    }
                }
            } else if (request.ui === "back") {
                if (pageStack.depth > 1) pageStack.pop()
            } else if (request.ui === "show_account") {
                app.showAccount(request.account)
            } else if (request.ui === "add_account") {
                rustrx.addAccount()
            } else if (request.ui === "verify_notice") {
                // as after a new login: the same waits and checks
                app.activate()
                app.verifyNoticeTest = true
                app.verifyNoticeDone = false
                verifyNotice.restart()
            }
        }
    }

    // A picture made into a custom emoji (promised to dodoradio): the
    // system's square crop (pages/EmojiCropDialog, Sailfish.Gallery), then
    // its name (NewEmojiDialog); where the Gallery module is missing, the
    // name only, and the middle square is taken. Both end back on `back`;
    // `replacing`, the More… page it came from, goes (as MessageActions'
    // pages do). The dialogs are made here, not by the stack (the crop
    // writes its file after it left the screen, the stack would destroy
    // it first), held by emojiFlow (no visual parent: nothing shows before
    // it is pushed), and destroyed once both are out of the stack and the
    // crop is done; the square's file goes after them.
    property Component _emojiCrop
    QtObject { id: emojiFlow }
    // `pack`: a room's pack the picture goes into (room_id, state_key,
    // type; the pack editor), null for one's own
    function makeEmoji(path, back, replacing, pack) {
        var file = String(path).indexOf("file://") === 0 ? String(path).slice(7) : String(path)
        if (!_emojiCrop) _emojiCrop = Qt.createComponent(Qt.resolvedUrl("pages/EmojiCropDialog.qml"))
        var naming = Qt.createComponent(Qt.resolvedUrl("pages/NewEmojiDialog.qml"))
        var props = { path: file, acceptDestination: back, acceptDestinationAction: PageStackAction.Pop, pack: pack || null }
        var crop = null
        var checked = null
        if (_emojiCrop.status !== Component.Ready) {
            console.log("emoji: no crop dialog, the middle square:", _emojiCrop.errorString())
        } else {
            props.path = rustrx.emojiCropPath()
            props.ready = false
        }
        var named = naming.createObject(emojiFlow, props)
        if (_emojiCrop.status === Component.Ready) {
            crop = _emojiCrop.createObject(emojiFlow, { source: "file://" + file.split("/").map(encodeURIComponent).join("/"), target: props.path, acceptDestination: named })
            // Add only once the square decodes: `edited` says the editor
            // is done, not that its file reads (0.8.7, the first crop once
            // wrote one that did not, and Add was on)
            crop.edited.connect(function () { rustrx.checkEmojiCrop(props.path) })
            checked = function (path, error) {
                if (path !== props.path) return
                if (!error.length) named.ready = true
                else if (!named.ready) named.cropFailed = true
            }
            rustrx.emojiCropChecked.connect(checked)
            // failed: the crop view said so in its own notification
            crop.finished.connect(function () { if (!crop.editSuccessful && crop.editInProgress === false && !named.ready) named.cropFailed = true })
        }
        var inStack = function (page) { return !!page && !!pageStack.find(function (p) { return p === page }) }
        var gone = false
        var cleanUp = function () {
            if (gone || inStack(named) || inStack(crop)) return
            if (crop && crop.editInProgress) { crop.finished.connect(cleanUp); return }
            gone = true
            if (checked) rustrx.emojiCropChecked.disconnect(checked)
            named.destroy()
            if (crop) {
                crop.destroy()
                // the square goes after the dialog that watches it
                rustrx.dropEmojiCrop(props.path)
            }
        }
        named.statusChanged.connect(function () { if (named.status === PageStatus.Inactive) cleanUp() })
        if (crop) crop.statusChanged.connect(function () { if (crop.status === PageStatus.Inactive) cleanUp() })
        var first = crop || named
        if (replacing) pageStack.replace(first)
        else pageStack.animatorPush(first)
    }
    Connections {
        target: rustrx
        onAccountsChanged: app.updateOwnReader()
        onStateChanged: app.updateOwnReader()
        onEmoteReady: {
            if (!app.markerAsked[mxc]) return
            delete app.markerAsked[mxc]
            app.markerPictures++
        }
        onEmoteAdded: {
            if (roomId.length) {
                //: %1 the shortcode an image got in a room's pack (the pack editor)
                //% "Added :%1: to the pack"
                Notices.show(qsTrId("rustrx-no-pack-image-added").arg(shortcode), Notice.Short)
                return
            }
            //: %1 the shortcode a custom emoji got in the user's own pack
            //% "Added :%1: to your emoji"
            Notices.show(qsTrId("rustrx-no-emote-added").arg(shortcode), Notice.Short)
        }
    }

    // the call page on the add-on Gecko 153 WebView where it is installed
    // (OpenRepos, sailfish-components-webview-qt5-next153): Gecko 115 can
    // not do encrypted calls. Otherwise the system's WebView.
    property string _callPage
    property bool _callNext153
    function callEngineNext153() {
        callPage()
        return _callNext153
    }
    // the open Element Call page (CallPage sets it), with the room's chat
    // attached to it
    property Item elementCallPage: null
    // Every Element Call start from the UI goes through here (call-gate.js):
    // back to this room's open call, the add-on's page for an encrypted
    // room on Gecko 115, else the start
    // allowCalls: the answer about the room's call permissions
    // (CallsClosedDialog, after "calls_closed"): true opens calls to
    // everyone, false calls as it is; not given, the core may ask
    function startElementCall(roomId, allowCalls) {
        var open = elementCallPage ? elementCallPage.roomId : ""
        var step = CallGate.elementCallStep(rustrx.roomInfo(roomId), callEngineNext153(), open, roomId, rustrx.restrictedMode)
        console.log("calls: start", step)
        //: a setting, choice or action restricted mode turns off (Settings > Privacy)
        //% "Not available in restricted mode."
        if (step === "restricted") Notices.show(qsTrId("rustrx-la-not-in-restricted"), Notice.Short)
        else if (step === "return") {
            // from the chat attached to the call page: back to it
            if (pageStack.previousPage() === elementCallPage) pageStack.navigateBack()
            else pageStack.pop(elementCallPage)
        }
        else if (step === "addon") pageStack.push(Qt.resolvedUrl("pages/CallAddonDialog.qml"))
        else {
            var c = { cmd: "call_start", room_id: roomId }
            if (allowCalls === true || allowCalls === false) c.allow_calls = allowCalls
            rustrx.command(c)
        }
    }
    function callPage() {
        if (!_callPage) {
            var next = Qt.resolvedUrl("pages/CallPageNext153.qml")
            var c = Qt.createComponent(next)
            _callNext153 = c.status === Component.Ready
            _callPage = _callNext153 ? next : Qt.resolvedUrl("pages/CallPage.qml")
            console.log("calls: web engine", c.status === Component.Ready ? "Gecko 153 add-on" : "system")
        }
        return _callPage
    }

    // a join rule as people say it; space: the space's name where the rule
    // lets its members in
    // a role or permission given across a space: in how many rooms, and
    // where it failed (space_levels with applied)
    function spaceLevelsDone(result) {
        var done = result.rooms.filter(function (r) { return r.outcome === "changed" }).length
        var failed = result.rooms.filter(function (r) { return r.outcome === "failed" }).length
        //: %n rooms of a space where a role or permission was changed
        //% "Changed in %n rooms"
        Notices.show(qsTrId("rustrx-no-space-levels-done", done)
                     //: %n rooms of a space where the change was refused by the server
                     //% ", refused in %n"
                     + (failed > 0 ? qsTrId("rustrx-no-space-levels-failed", failed) : ""), Notice.Long)
    }

    function joinRuleName(rule, space) {
        //% "Only invited people"
        if (rule === "invite") return qsTrId("rustrx-la-rule-invite")
        //% "Ask to join"
        if (rule === "knock") return qsTrId("rustrx-la-rule-knock")
        //% "Anyone"
        if (rule === "public") return qsTrId("rustrx-la-rule-public")
        //: %1 a space
        //% "Members of %1"
        if (rule === "restricted") return space && space.length ? qsTrId("rustrx-la-rule-restricted").arg(space)
        //% "Members of its spaces"
                                                                  : qsTrId("rustrx-la-rule-restricted-any")
        //% "Space members, others ask"
        if (rule === "knock_restricted") return qsTrId("rustrx-la-rule-knock-restricted")
        return rule
    }

    // each room's permissions and settings as the core last sent them
    // (room_settings), per account and room: the message rows ask what one
    // may do in a room, and two accounts can share one
    property var roomSettingsById: ({})
    function roomSettingsKey(roomId) { return rustrx.accountKey + "/" + roomId }
    Connections {
        target: rustrx
        onRoomSettings: {
            var all = {}
            for (var k in app.roomSettingsById) all[k] = app.roomSettingsById[k]
            all[roomSettingsKey(settings.room_id)] = settings
            app.roomSettingsById = all
        }
    }
    // an invitation held back (invite with check): no profile found for
    // the person; asked before it goes, once the invitation dialog that
    // sent it has gone (a push during its transition is refused)
    property var inviteAsk: null
    Connections {
        target: rustrx
        onInviteUnknown: { app.inviteAsk = ask; inviteAskLater.restart() }
    }
    Timer {
        id: inviteAskLater
        interval: 200
        onTriggered: {
            if (!app.inviteAsk) return
            if (pageStack.busy) { restart(); return }
            var a = app.inviteAsk
            app.inviteAsk = null
            pageStack.push(Qt.resolvedUrl("pages/InviteUnknownDialog.qml"),
                           { roomId: a.room_id, userId: a.user_id, reason: a.reason || "" })
        }
    }

    // the kinds of change a room's timeline leaves out (open_room's hide):
    // Settings > App > Chat view, unless the room's page chose for it
    function hiddenKinds(roomId) {
        return HiddenKinds.forRoom(cfg.hideChanges, cfg.hideKinds, HiddenKinds.roomChoice(cfg.roomHideChanges, roomId))
    }

    function roomMay(roomId) {
        var s = roomSettingsById[roomSettingsKey(roomId)]
        return s && s.may ? s.may : ({})
    }
    // a sender's role in a room for the badge beside their name in the
    // chat (roles.js): "creator", "admin", "moderator", or ""
    function senderRole(roomId, userId) {
        return Roles.senderRole(roomSettingsById[roomSettingsKey(roomId)], userId)
    }
    function roleText(role) {
        if (role === "creator") return qsTrId("rustrx-la-role-creator")
        if (role === "admin") return qsTrId("rustrx-la-role-admin")
        if (role === "moderator") return qsTrId("rustrx-la-role-moderator")
        return ""
    }
    function roomPinned(roomId) {
        var s = roomSettingsById[roomSettingsKey(roomId)]
        return s && s.pinned ? s.pinned : []
    }

    // "as <account>" on the pages that start a chat, a room or a join,
    // while more than one account is logged in; "" otherwise
    function actingAs() {
        var label = serviceBridge.call("loggedInLabel", [rustrx.accountKey])
        //: under the title of the pages that start a chat or a room or join one, with several accounts: %1 the account that does it (its name, or its Matrix id)
        //% "as %1"
        return label.length ? qsTrId("rustrx-la-acting-as").arg(label) : ""
    }

    // the open requests to join one room or space
    function knockCount(roomId) {
        var n = 0, all = rustrx.knockRequests
        for (var i = 0; i < all.length; i++) if (all[i].room_id === roomId) n++
        return n
    }

    function showKnocks() {
        if (pageStack.busy) { knocksRetry.restart(); return }
        var top = pageStack.currentPage
        if (top && top.objectName === "knocks") return
        pageStack.push(Qt.resolvedUrl("pages/KnockPage.qml"))
    }
    Timer { id: knocksRetry; interval: Tunables.retryIntervalMs; onTriggered: app.showKnocks() }

    // another account in front: the shown account's pages go first (they
    // send their last receipt and draft to their own account as they
    // leave), then the switch. keepPage: the page asking stays (Settings
    // switch there and show the other account's settings)
    property bool switchingAccount
    // the account shown before the last switch: where back from a login
    // page that was stacked above the list leads
    property int previousAccount: -1
    // a logged-in account other than the shown one, the one shown before
    // preferred; -1 for none
    function otherLoggedIn() {
        var all = rustrx.accounts
        var other = -1
        for (var i = 0; i < all.length; i++) {
            if (!all[i].logged_in || all[i].key === rustrx.accountKey) continue
            if (all[i].key === previousAccount) return previousAccount
            if (other < 0) other = all[i].key
        }
        return other
    }
    // a stacked login page left by back, not logged in: the account before
    function loginLeft() {
        if (switchingAccount || rustrx.loggedIn) return
        var key = otherLoggedIn()
        if (key >= 0) showAccount(key)
    }
    function showAccount(key, keepPage) {
        if (key === rustrx.accountKey) return
        switchingAccount = true
        previousAccount = rustrx.accountKey
        var main = pageStack.find(function (p) { return p.objectName === "main" })
        if (main && !keepPage) pageStack.pop(main, PageStackAction.Immediate)
        accountSwitch.key = key
        accountSwitch.restart()
    }
    Timer {
        id: accountSwitch
        property int key
        // after the pages that went are gone
        interval: Tunables.accountSwitchMs
        onTriggered: {
            if (pageStack.busy) { restart(); return }
            rustrx.switchAccount(key)
            app.switchingAccount = false
            app.resumeVerifications()
        }
    }

    // held: opened by another app's link, no read receipt before the
    // user's first touch in the room (IPC7)
    function showRoom(roomId, held) {
        held = held === true
        if (rustrx.openRoomId === roomId) {
            var open = held && app.roomPageOf(roomId)
            if (open) open.holdUntilTouch()
            return
        }
        // its account is still coming to the front
        if (switchingAccount) { pendingRoom = roomId; pendingRoomHeld = held; pendingRoomRetry.restart(); return }
        var main = pageStack.find(function (p) { return p.objectName === "main" })
        // a page transition in flight refuses the pop and the push below
        // (a search's or the inbox's landing while a page still moves)
        if (!main || !rustrx.roomInfo(roomId).name || pageStack.busy) { pendingRoom = roomId; pendingRoomHeld = held; pendingRoomRetry.restart(); return }
        pendingRoom = ""
        pendingRoomHeld = false
        pageStack.pop(main, PageStackAction.Immediate)
        // an invitation is answered in the list: its tab, where it sits on top
        var info = rustrx.roomInfo(roomId)
        if (info.state === "invited") { main.showTab(info.is_dm ? 1 : 0); return }
        if (info.is_space) {
            pageStack.push(Qt.resolvedUrl("pages/SpacePage.qml"), { spaceId: roomId, spaceName: info.name || "" }, PageStackAction.Immediate)
            return
        }
        rustrx.perf("room_push")
        pageStack.push(Qt.resolvedUrl("pages/RoomPage.qml"),
                       { roomId: roomId, roomName: rustrx.roomInfo(roomId).name || "", receiptHeld: held }, PageStackAction.Immediate)
        // a call's page went with the pop: back on top of the room
        if (app.call.state !== "idle") showVoip()
    }

    // TEST ONLY (dev hook room_search): the room's search over its page,
    // once the room's page is in front
    Timer {
        id: devRoomSearch
        property string roomId
        property string term
        // a day's start (ms): searched back to it, as a picked date is
        property real until
        interval: Tunables.accountSwitchMs
        onTriggered: {
            var room = app.roomPageOf(roomId)
            if (!room || pageStack.busy || pageStack.currentPage !== room) { restart(); return }
            var search = pageStack.push(Qt.resolvedUrl("pages/RoomSearchPage.qml"), { roomId: roomId, roomName: room.roomName, typed: term })
            if (until > 0) search.searchBack(until)
        }
    }

    // TEST ONLY (dev hook live_location): the live location page once the
    // room's page is in front, and the share started as Share starts it
    Timer {
        id: devLive
        property string roomId
        property int minutes
        interval: Tunables.accountSwitchMs
        onTriggered: {
            var room = app.roomPageOf(roomId)
            if (!room || pageStack.busy || pageStack.currentPage !== room) { restart(); return }
            pageStack.push(Qt.resolvedUrl("pages/LiveLocationPage.qml"), { roomId: roomId })
            if (minutes > 0) app.liveShare.start(rustrx.accountKey, roomId, minutes * 60000)
        }
    }

    // debug: close the app as the tile's close does
    DebugValue { id: debugClose; name: "debugClose"; defaultValue: false }
    Connections { target: debugClose; onValueChanged: if (debugClose.value === true) rustrx.closeWindow() }
    // debug: back to the home screen (to look at the tile)
    DebugValue { id: debugMinimize; name: "debugMinimize"; defaultValue: false }
    Connections { target: debugMinimize; onValueChanged: if (debugMinimize.value === true) app.deactivate() }
    // debug: long code lines scroll sideways in their box instead of
    // wrapping (to try against the back swipe); inline code without
    // RichText (to measure its cost on the same rows). MessageDelegate reads them
    DebugValue { id: debugCodeScroll; name: "debugCodeScroll"; defaultValue: false }
    readonly property bool codeScroll: debugCodeScroll.value === true
    DebugValue { id: debugCodeRich; name: "debugCodeRich"; defaultValue: true }
    readonly property bool codeRich: debugCodeRich.value !== false
    // dconf debugCodeColours false: code blocks without syntax colours, for
    // measuring (code-blocks.js highlight)
    DebugValue { id: debugCodeColours; name: "debugCodeColours"; defaultValue: true }
    readonly property bool codeColours: debugCodeColours.value !== false
    readonly property var codePalette: ({ keyword: Tunables.codeKeyword, string: Tunables.codeString,
                                          comment: Tunables.codeComment, number: Tunables.codeNumber,
                                          added: Tunables.codeAdded, removed: Tunables.codeRemoved })

    Component.onCompleted: {
        rustrx.perf("qml_completed")
        updateOwnReader()
        mainBeforeLogin = rustrx.sessionSaved
        pageStack.push(rustrx.sessionSaved ? Qt.resolvedUrl("pages/MainPage.qml") : startPage, {}, PageStackAction.Immediate)
        // the old "Round avatars" switch, off: square corners, once
        if (!cfg.roundAvatars) { cfg.avatarCorners = 0; cfg.roundAvatars = true }
        applyClosedMode(); route()
        // a call that rang before the window was there (handed over)
        if (cfg.forceCallUi && rustrx.voip.state === "incoming" && !rustrx.voip.quiet) { lastVoipState = "incoming"; ringUp(null) }
        // the store key was asked for before the window existed (SEC3)
        if (rustrx.storeKeyLost) storeKeyLostNotice.restart()
    }

    // custom emoji in messages: a little taller than the text, like an emoji
    Binding { target: rustrx.timeline; property: "emoteSize"; value: Math.round(Theme.fontSizeMedium * app.chatScale * Tunables.emoteScale) }
    Binding { target: rustrx.thread; property: "emoteSize"; value: Math.round(Theme.fontSizeMedium * app.chatScale * Tunables.emoteScale) }
    // a message of emoji only, drawn big (Element's); messages as plain
    // text where "Show formatting" is off (Settings > App)
    Binding { target: rustrx.timeline; property: "bigEmojiSize"; value: Math.round(Theme.fontSizeMedium * app.chatScale * Tunables.bigEmojiScale) }
    Binding { target: rustrx.thread; property: "bigEmojiSize"; value: Math.round(Theme.fontSizeMedium * app.chatScale * Tunables.bigEmojiScale) }
    Binding { target: rustrx; property: "twemoji"; value: app.settings.twemoji }
    Binding { target: rustrx.timeline; property: "plainText"; value: !app.settings.formattedMessages }
    Binding { target: rustrx.thread; property: "plainText"; value: !app.settings.formattedMessages }
}
