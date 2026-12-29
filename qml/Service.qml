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
import Nemo.Notifications 1.0
import Nemo.KeepAlive 1.2
import Nemo.Ngf 1.0
import Nemo.Configuration 1.0
import Nemo.Policy 1.0
import "components"
import "reply-wait.js" as ReplyWait
import "tones.js" as Tones

// Notifications and, in background mode, the wake job, apart from the pages
// (harbour-rustrx.qml reaches this as `service`).
//
// A window here lives exactly as long as its process: the home screen
// crashed when a running app's window was taken down or made later
// (lipstick 0.37.6, a WindowPixmapItem on a deleted surface). So in
// background mode closing the app ends it as everywhere on Sailfish, and a
// stand-in without a window (rustrx.standIn, the user unit) takes over the
// notifications until the app is opened again.
Item {
    id: service

    // A resource set of the class "aliencall", registered with the
    // process and never acquired: it puts the app's streams in the audio
    // policy's group "aliencall" (App Support's calls) until Qt
    // Multimedia's set (the class "player", registered again whenever a
    // voice message, a video or the tone picker plays) takes the group
    // over for the rest of the run: the policy keeps one stream match per
    // app (pulseaudio-policy-enforcement 14.2.50), and of two that are the
    // same the last one wins. So a call after a played sound is in
    // "player", as through 0.9.3. Never acquired: an acquired "aliencall"
    // set is a VoIP call to the policy (call state "voip"), and the volume
    // keys then set the call volume, not the one a voice message or a
    // video plays at (0.9.4 and 0.9.5, dopi04's report). docs/CALLS.md,
    // "The earpiece".
    Permissions {
        enabled: false
        applicationClass: "aliencall"
        Resource { type: Resource.AudioPlayback; optional: false }
    }

    // this engine's own copy of the settings (components/Settings.qml)
    Settings { id: cfg }
    // TEST ONLY: rings post in the silent category (a volume key's,
    // silenceRing), so test calls ring without a sound on the phones; dev
    // mode only: dconf write /apps/harbour-rustrx/debugSilentRings true
    DebugValue { id: debugSilentRings; name: "debugSilentRings"; defaultValue: false }
    // whether a notification shows the message itself or only a count
    property alias notifyText: cfg.notifyText
    // who and which chat, outside the app (notifications; the cover reads it too)
    property alias chatDetails: cfg.chatDetails
    property alias notifyReply: cfg.notifyReply
    property alias notifyReactions: cfg.notifyReactions
    property alias notifyJoins: cfg.notifyJoins
    property alias notifyEmoji: cfg.notifyEmoji
    // the stand-in's line in the events view, on unless switched off
    property alias showBackgroundLine: cfg.showBackgroundLine
    // the accounts this phone shows no notifications of (accountSilent)
    property alias silentAccounts: cfg.silentAccounts

    // The sounds of rings and messages (tones.js): the phone's by default,
    // through the categories' feedback; a chosen tone (App > Notifications,
    // or the room's own) is played here through ngfd, in the very event the
    // category names, with only its file given: ngfd keeps the ringer
    // volume (x-ringtone-volume), the profile's silence and its in-call
    // rules. The category then has no sound of its own. lipstick plays no
    // sound in Do not disturb, nor do these.
    ConfigurationValue { id: doNotDisturb; key: "/lipstick/do_not_disturb"; defaultValue: false }
    function userOf(account) {
        var all = rustrx.accounts
        for (var i = 0; i < all.length; i++) if (all[i].key === account) return all[i].user_id || ""
        return ""
    }
    // kind: "ring" or "message"; "" the phone's own
    function toneFor(account, roomId, kind) {
        return Tones.toneFor(Tones.parse(cfg.roomTones), userOf(account), roomId, kind,
                             kind === "ring" ? cfg.ringtone : cfg.messageTone)
    }
    function roomTone(userId, roomId, kind) {
        return Tones.roomTone(Tones.parse(cfg.roomTones), userId, roomId, kind)
    }
    function setRoomTone(userId, roomId, kind, file) {
        cfg.roomTones = Tones.withRoomTone(Tones.parse(cfg.roomTones), userId, roomId, kind, file)
    }
    // a message's chosen sound, once (the LED is the category's,
    // communication_led, while the line is up)
    NonGraphicalFeedback {
        id: messageTone
        event: "chat_exists"
        property string file
        properties: [
            NgfProperty { name: "sound.filename"; value: messageTone.file },
            NgfProperty { name: "media.leds"; value: false }
        ]
    }
    // the chosen message sound of each room's line, by noteKey ("" none)
    property var noteTones: ({})
    function playMessageTone(file) {
        if (!file || doNotDisturb.value === true) return
        messageTone.stop()
        messageTone.file = file
        messageTone.play()
    }

    Connections {
        target: rustrx
        // every room notifies, also while Rustrx is open, except the room in
        // front of you (dodoradio: a chat open, the others went silent; on
        // the cover, the open one did). The stand-in has no window, and
        // without one Qt reports it active
        // every account's rooms notify (account: whose); not the shown
        // account's room in front of you
        onNewMessages: {
            if (service.accountSilent(account)) return
            if (!rustrx.standIn && Qt.application.state === Qt.ApplicationActive && !rustrx.screenLocked && !service.appLocked
                    && account === rustrx.accountKey && roomId === rustrx.openRoomId) return
            service.notify(account, roomId, roomName, count, fresh)
        }
        // the message a notification went without came: its text in place
        onLatestCame: service.notifyLatest(account, roomId)
        // read here or in another client: the banner and its line go
        onRoomRead: { service.closeNotification(account, roomId); service.closeJoins(account, roomId) }
        // the notification's "Mark as read": it goes at once, the receipt
        // follows when logged in (a process woken for it logs in first)
        onMarkReadRequested: {
            service.closeNotification(account, roomId)
            service.markRead(roomId, undefined, undefined, account)
        }
        // its reply field and emoji buttons: answered means read. A reply
        // is followed until the server has it, and one that failed is said
        // in a notification of its own, its text kept as the room's draft
        // (0.8 audit: it was lost without a trace, the room marked read)
        onReplyRequested: {
            service.closeNotification(account, roomId)
            service.whenLoggedIn(account, { cmd: "notification_reply", room_id: roomId, body: text })
        }
        onReplySent: service.markRead(roomId, undefined, undefined, account)
        onReplyFailed: service.notifyReplyFailed(account, roomId, kept)
        onMemberJoined: if (service.notifyJoins && !service.accountSilent(account)) service.notifyJoin(account, roomId, roomName, name)
        onReactRequested: {
            service.closeNotification(account, roomId)
            service.countEmoji(key)
            service.whenLoggedIn(account, { cmd: "react", room_id: roomId, event_id: eventId, key: key })
            service.markRead(roomId, undefined, undefined, account)
        }
        // the core sets offline at every login; anything else is sent then
        onAccountsChanged: {
            service.flushPending()
            var all = rustrx.accounts
            var now = {}, state = service.presenceNow()
            for (var i = 0; i < all.length; i++) {
                if (!all[i].logged_in) continue
                now[all[i].key] = true
                if (!service.presenceSet[all[i].key] && state !== "offline")
                    rustrx.commandTo(all[i].key, { cmd: "set_presence", presence: state })
            }
            // one logged out and in again is set again
            service.presenceSet = now
        }
        // from someone we share no room with: no banner, if so set
        onInvited: if ((known || cfg.strangerInvites) && !service.accountSilent(account)) service.notifyInvite(account, roomId, roomName, inviter, direct)
        onInviteGone: service.closeInvite(account, roomId)
        onCallRing: service.ringCall(account, roomId, roomName, senderName, ring, eventId, expiresMs)
        onNewKnock: if (!service.accountSilent(account)) service.notifyKnock(account, roomName, isSpace, name, reason)
        onPushNotification: if (!service.accountSilent(account)) service.notifyPush(account, roomId, eventId, roomName, senderName, body, isDm, provisional)
        onPushRetracted: service.retractPush(account, roomId, eventId)
        // each account's requests have their own line
        onAccountKnocksChanged: if (rustrx.knockCountIn(account) === 0) service.closeKnocks(account)
        // logged out here: none of its notifications stays up
        onAccountLoggedOut: service.closeAccount(account)
        onCallAnswered: service.stopRinging(roomId, false)
        onUnreadChanged: if (rustrx.standIn) console.log("stand-in: unread", rustrx.unreadTotal, "in", rustrx.unreadChats)
        onOpenRoomChanged: if (rustrx.openRoomId.length) { service.closeNotification(rustrx.accountKey, rustrx.openRoomId); service.stopRinging(rustrx.openRoomId, false); service.closeMissed(rustrx.accountKey, rustrx.openRoomId) }
        onQuitRequested: standInNote.close()
    }
    // the accounts whose presence was set since they logged in here
    property var presenceSet: ({})
    // What others see of every account (Settings > Account, and Privacy's
    // "Show me as online", which decides whether Rustrx ever sends online):
    // "auto" is online while Rustrx is in front and the screen on, else
    // unavailable (the stand-in's syncs too); without that switch offline.
    function presenceNow() {
        var mode = cfg.presenceMode
        if (mode === "unavailable" || mode === "offline") return mode
        if (!cfg.showOnline) return "offline"
        if (mode === "online") return "online"
        return service.inFront ? "online" : "unavailable"
    }
    // the stand-in has no window, and without one Qt reports it active
    readonly property bool inFront: !rustrx.windowless && Qt.application.state === Qt.ApplicationActive && !rustrx.screenLocked
                                    && !appLocked
    // the window's app lock shield is up (harbour-rustrx.qml sets it)
    property bool appLocked: false
    // to every logged-in account; a setting changed goes out at once (the
    // status message kept), the app's coming and going with the next sync
    function sendPresence(immediate) {
        var all = rustrx.accounts, state = presenceNow()
        for (var i = 0; i < all.length; i++)
            if (all[i].logged_in)
                rustrx.commandTo(all[i].key, { cmd: "set_presence", presence: state, immediate: immediate })
    }
    onInFrontChanged: if (cfg.presenceMode === "auto" && cfg.showOnline) service.sendPresence(false)
    Connections {
        target: cfg
        onPresenceModeChanged: service.sendPresence(true)
        onShowOnlineChanged: service.sendPresence(true)
    }
    // a classic call (Voip) rings like an Element Call ring; Answer and
    // Decline reach it through the same notification actions
    Connections {
        target: rustrx.voip
        onIncoming: service.ringCall(rustrx.voipAccount(), roomId, roomName, peerName, true, "", ringMs, rustrx.voip.quiet)
        onChanged: if (rustrx.voip.state !== "incoming") service.stopRinging(rustrx.voip.roomId, service.voipUnanswered())
    }

    // a notification's action: a call to Rustrx's D-Bus interface; args and
    // label (the button's text) only where the action has them
    // viaPush: to the push connector's name, so that with Rustrx closed the
    // window-less push process takes it instead of the app opening
    function action(name, method, args, label, viaPush) {
        var a = {
            "name": name,
            "service": viaPush ? rustrx.connectorName : rustrx.busName,
            "path": rustrx.objectPath,
            "iface": rustrx.interfaceName,
            "method": method
        }
        if (args) a["arguments"] = args
        if (label) a["displayName"] = label
        return a
    }

    // commands from a notification's buttons: a process woken for one
    // (push wake) logs in first, so they wait for it
    // account: whose (Account key); none means the shown account; at:
    // when it was first queued (a reply waits Tunables.replyLoginWaitMs)
    property var pendingCommands: []
    function whenLoggedIn(account, cmd, at) {
        if (account === undefined) account = rustrx.accountKey
        if (rustrx.accountLoggedIn(account)) {
            rustrx.commandTo(account, cmd)
            return
        }
        pendingCommands.push({ account: account, cmd: cmd, at: at || Date.now() })
        if (ReplyWait.isReply(pendingCommands[pendingCommands.length - 1])) replyLoginWait.start()
    }
    function flushPending() {
        var waiting = pendingCommands
        pendingCommands = []
        for (var i = 0; i < waiting.length; i++) whenLoggedIn(waiting[i].account, waiting[i].cmd, waiting[i].at)
    }
    // a reply whose account is not logged in in time (its session ended,
    // no network for the login) is not sent: said in the room's line
    // (Rustrx::replyGaveUp), never kept waiting without end
    Timer {
        id: replyLoginWait
        interval: 1000
        repeat: true
        onTriggered: {
            var r = ReplyWait.split(service.pendingCommands, Date.now(), Tunables.replyLoginWaitMs)
            service.pendingCommands = r.keep
            for (var i = 0; i < r.gaveUp.length; i++) rustrx.replyGaveUp(r.gaveUp[i].account, r.gaveUp[i].roomId)
            if (!ReplyWait.waitsForReply(r.keep)) stop()
        }
    }
    // shown: false leaves the unread line where it is (the room page moves
    // it when the room is left); eventId: read up to this message only,
    // else the whole room; account: whose room (the shown account's if none)
    function markRead(roomId, shown, eventId, account) {
        // the privacy switch: a private receipt moves only our own marker
        var c = { cmd: "mark_read", room_id: roomId, "private": !cfg.sendReceipts, marker: shown !== false }
        if (eventId) c.event_id = eventId
        whenLoggedIn(account, c)
    }

    // the emoji used most (five; the defaults fill up until five have been
    // used), for the picker and the notifications' buttons
    // what may stand in the quick reactions (the author's rule): an emoji,
    // or text of at most 4 characters, never a Matrix address (a room id
    // landed there on dodoradio's phone and ran over its neighbours)
    function quickReaction(key) {
        if (!key || /:\/\//.test(key) || /^[!@#$+][^\s:]*:\S/.test(key)) return false
        return rustrx.twemojiPicture(key).length > 0 || key.length <= 4
    }
    function favouriteEmoji() {
        var counts = {}
        try { counts = JSON.parse(cfg.emojiCounts || "{}") } catch (e) {}
        var used = Object.keys(counts).filter(quickReaction)
                .sort(function (a, b) { return counts[b] - counts[a] }).slice(0, Tunables.recentEmojiCount)
        var defaults = ["👍", "❤️", "😂", "😮", "😢"]
        for (var i = 0; used.length < Tunables.recentEmojiCount && i < defaults.length; i++)
            if (used.indexOf(defaults[i]) < 0) used.push(defaults[i])
        return used
    }
    function countEmoji(emoji) {
        if (!quickReaction(emoji)) return
        var counts = {}
        try { counts = JSON.parse(cfg.emojiCounts || "{}") } catch (e) {}
        counts[emoji] = (counts[emoji] || 0) + 1
        cfg.emojiCounts = JSON.stringify(counts)
    }

    // a room notification's buttons, in this order: open (a tap), Reply (a
    // text field in the notification), Mark as read, three emoji on the
    // latest message; reply and emoji can be switched off in Settings.
    // lipstick puts the buttons in one row while they fit and stacks every
    // one of them otherwise: these fit a phone's row (Jolla Phone 2026: 871
    // of 972 px). With push on and a distributor there, Mark as read and the
    // emoji go to the push connector, so a closed Rustrx answers them
    // without its window; without a distributor nobody may own that name and
    // they would be lost, and while another app holds it (audit 0.8.4 IPC2)
    // they would reach that app, so then they go to the app's own name (with
    // Rustrx closed a tap then opens it). Reply always goes there: the text
    // typed into it must reach no other app (IPC2).
    // the user's three from Settings; the default when none are left
    readonly property var notificationEmoji: {
        var picked = String(cfg.notifyEmoji || "").split(/\s+/).filter(function (e) { return e.length > 0 }).slice(0, 3)
        return picked.length ? picked : ["👍", "😀", "👎"]
    }
    // the emoji a line's buttons offer for eventId
    function offeredEmoji(eventId) {
        return cfg.notifyReactions && eventId && eventId.length ? notificationEmoji : []
    }
    // a room line goes up: its Reply, Mark as read and emoji are taken only
    // while it is (rustrx.notePosted, the audit's IPC1)
    // a line without a banner: the preview set empty explicitly, as the
    // notifications plugin fills a preview it has no value for with the
    // title and text at publish (0.9.4 B5: the quiet line's banner on the
    // jp26); an empty value on a new line is no change to it, so it is set
    // to something first
    function noPreview(n) {
        n.previewSummary = "-"
        n.previewSummary = ""
        n.previewBody = "-"
        n.previewBody = ""
    }
    function publishRoom(n, account, roomId, eventId) {
        rustrx.notePosted(account, roomId, eventId || "", offeredEmoji(eventId))
        n.publish()
        // a chosen sound with each line that shows its banner (a quiet
        // update, the text of a push arriving, has none)
        var tone = noteTones[noteKey(account, roomId)]
        if (tone && (n.previewSummary !== "" || n.previewBody !== "")) playMessageTone(tone)
    }
    // each names its account (as text: the arguments arrive as written)
    function roomActions(account, roomId, eventId) {
        var viaPush = rustrx.push.enabled && rustrx.push.available && !rustrx.push.blocked
        var a = String(account)
        var actions = [ action("default", "openAccountRoom", [ a, roomId ]) ]
        if (cfg.notifyReply) {
            //% "Reply"
            var reply = action("reply", "replyFromAccountNotification", [ a, roomId ], qsTrId("rustrx-me-notification-reply"))
            reply["type"] = "input"
            actions.push(reply)
        }
        //: notification button: keep it as short as you can, a notification's buttons stand in one row only while all of them fit
        //% "Mark as read"
        actions.push(action("mark_read", "markAccountRoomRead", [ a, roomId ], qsTrId("rustrx-me-notification-read"), viaPush))
        if (cfg.notifyReactions && eventId && eventId.length) {
            var emoji = offeredEmoji(eventId)
            for (var i = 0; i < emoji.length; i++)
                actions.push(action("react" + i, "reactFromAccountNotification", [ a, roomId, eventId, emoji[i] ], emoji[i], viaPush))
        }
        return actions
    }

    // the per-session switch (App > Notifications): this phone shows nothing
    // of an account in its list (its calls and push registration: Rustrx::
    // accountSilent); verifications still ask
    function silentIds() {
        try { return JSON.parse(cfg.silentAccounts || "[]") } catch (e) { return [] }
    }
    function accountSilent(account) {
        var ids = silentIds()
        if (!ids.length) return false
        var all = rustrx.accounts
        for (var i = 0; i < all.length; i++)
            if (all[i].key === account) return ids.indexOf(all[i].user_id) >= 0
        return false
    }
    function setAccountSilent(userId, silent) {
        var ids = silentIds().filter(function (u) { return u !== userId })
        if (silent) ids.push(userId)
        cfg.silentAccounts = JSON.stringify(ids)
    }

    // With several accounts, which one a row or page is for: its name, or
    // its user id where another account has the same name; "" with one
    // account. Text, so it also tells accounts apart with the colours off.
    function accountLabel(key) {
        var all = rustrx.accounts
        if (all.length < 2) return ""
        var mine = null
        for (var i = 0; i < all.length; i++) if (all[i].key === key) mine = all[i]
        if (!mine) return ""
        var name = mine.name || ""
        for (var j = 0; j < all.length; j++) if (all[j].key !== key && all[j].name === name) name = ""
        return name.length ? name : (mine.user_id || "")
    }
    // accountLabel only while more than one account is logged in (one
    // whose session the server ended does not count): the pages that
    // start a chat, a room or a join say which account acts
    function loggedInLabel(key) {
        var all = rustrx.accounts, n = 0
        for (var i = 0; i < all.length; i++) if (all[i].logged_in) n++
        return n > 1 ? accountLabel(key) : ""
    }
    // a notification's title with its account after it, "<title> · <account>",
    // while more than one account is logged in (0.9.4 F36, the author's
    // D16; lipstick shows no subtitle); the title as it is otherwise
    function titled(title, account) {
        var label = loggedInLabel(account)
        return label.length ? title + " \u00b7 " + label : title
    }
    // a message notification's picture: its sender's (a direct chat's own
    // picture, else the room row's latest sender), rounded as the room list
    // has it; "" (the app's icon) without one, while chat details stay
    // inside Rustrx, or when the row's latest event is not eventId (a push)
    function senderIcon(info, eventId) {
        var path = info.is_dm ? info.avatar_path : info.preview_sender_avatar
        if (!chatDetails || !path) return ""
        if (eventId && !info.is_dm && info.latest_event_id !== eventId) return ""
        return rustrx.notificationIcon(path, cfg.roundAvatars ? cfg.avatarCorners / 100 : 0)
    }

    // one notification per room and account, updated in place: the events
    // view keeps a line per room, the banner shows the latest message
    property var roomNotifications: ({})
    property var roomPending: ({})
    function noteKey(account, roomId) { return account + "/" + roomId }
    function roomNote(account, roomId) {
        takeOverOld()
        var k = noteKey(account, roomId)
        var n = roomNotifications[k]
        if (!n) {
            n = notificationComponent.createObject(service, { roomId: roomId, account: account })
            roomNotifications[k] = n
        }
        // a line taken over from an earlier process keeps the category it
        // was posted with (before 0.4.8 x-nemo.messaging.im, no vibration);
        // with a chosen sound, the one without the phone's (Tones); kept
        // here by the line's key, as a line taken over has no property for it
        var tone = toneFor(account, roomId, "message")
        var tones = noteTones
        tones[k] = tone
        noteTones = tones
        n.category = tone ? "x-harbour-rustrx.messagetone" : "x-harbour-rustrx.message"
        return n
    }
    // count: the room's own notification count, as the server and the SDK
    // have it (a push before it, counted here, is replaced by it); fresh
    // false: the room's newest message is not the one counted (still
    // encrypted, or one's own), so the count only, its text once it comes
    // (notifyLatest)
    function notify(account, roomId, roomName, count, fresh) {
        if (holdsLine(account, roomId)) {
            heldLines[noteKey(account, roomId)] = { roomName: roomName, count: count }
            console.log("notify: held while the room rings, account", account)
            return
        }
        takeOverOld()
        var info = rustrx.roomInfoIn(account, roomId)
        // its newest message already had its line (a push in a process woken
        // for it, which keeps no counts: the app's first sync finds the count
        // risen): that line stays as it is, nothing posted. A quiet update of
        // it still sounded (lipstick plays a category's feedback at each
        // publish) or, in the silent category, showed an empty banner when
        // Rustrx was opened from the app grid (sopvkore; mo's tests,
        // 2026-12-23)
        if (fresh !== false && !info.latest_own && info.latest_event_id
                && rustrx.postedEvent(account, roomId) === info.latest_event_id) {
            roomPending[noteKey(account, roomId)] = count
            console.log("notify: its newest message was notified already, nothing posted")
            return
        }
        var n = roomNote(account, roomId)
        // the latest event one's own (a reaction from another device, mostly,
        // come in with the message it answers): not the news, the count says
        // it; in a direct chat the preview has no sender, so it read as the
        // other side's (2026-12-17)
        var shown = fresh !== false && !info.latest_own
        console.log("notify:", count, "account", account, "text:",
                    shown ? "newest" : info.latest_own ? "count, newest own" : "count, newest not there yet")
        var last = shown ? lineText(info) : ""
        var pending = count
        roomPending[noteKey(account, roomId)] = pending
        // not shown: the newest is one's own (or the older event the SDK
        // kept), so no reaction buttons for it; notifyLatest sets the event
        // once the message comes (moWerk's review of #9)
        var latest = shown ? (info.latest_event_id || "") : ""
        n.remoteActions = roomActions(account, roomId, latest)
        n.icon = senderIcon(info, "")
        n.summary = chatDetails ? roomName : "Rustrx"
        n.summary = titled(n.summary, account)
        n.previewSummary = n.summary
        //: notification body, %n new messages
        //% "%n new messages"
        n.body = last.length && notifyText ? last : qsTrId("rustrx-no-new-messages", pending)
        n.previewBody = n.body
        n.itemCount = pending
        publishRoom(n, account, roomId, latest)
    }
    function lineText(info) {
        return (info.preview_sender && chatDetails ? info.preview_sender + ": " : "") + (info.preview || "")
    }
    // the newest message a notification went without is there: its line
    // shows it, quietly (its banner and sound came with the count)
    function notifyLatest(account, roomId) {
        var n = roomNotifications[noteKey(account, roomId)]
        if (!n || holdsLine(account, roomId)) return
        var info = rustrx.roomInfoIn(account, roomId)
        var last = info.latest_own ? "" : lineText(info)
        console.log("notify: its newest message came, account", account)
        if (!last.length || !notifyText) return
        var latest = info.latest_event_id || ""
        n.remoteActions = roomActions(account, roomId, latest)
        n.icon = senderIcon(info, "")
        n.body = last
        noPreview(n)
        publishRoom(n, account, roomId, latest)
    }
    // an invitation: a banner, also while Rustrx is in front (they are easy
    // to miss in the list); a tap opens it, where it is accepted or declined
    function notifyInvite(account, roomId, roomName, inviter, direct) {
        takeOverOld()
        console.log("notify: invitation, account", account)
        var n = roomNote(account, roomId)
        var who = inviter.length ? inviter : roomName
        //: notification title for an invitation
        //% "Invitation"
        n.summary = qsTrId("rustrx-no-invitation")
        // no inviter's picture: the room's line may have shown a sender's
        n.icon = ""
        n.summary = titled(n.summary, account)
        n.previewSummary = n.summary
        n.body = !chatDetails
                //% "Someone invites you to a chat"
                ? qsTrId("rustrx-no-invite-hidden")
                : direct
                //: %1 who invites
                //% "%1 wants to chat with you"
                ? qsTrId("rustrx-no-invite-dm").arg(who)
                //: %1 who invites, %2 the room
                //% "%1 invites you to %2"
                : qsTrId("rustrx-no-invite-room").arg(who).arg(roomName)
        n.previewBody = n.body
        n.itemCount = 1
        // a new line has the room's buttons, without emoji
        publishRoom(n, account, roomId, "")
    }
    // an invitation answered some other way: its banner goes, also one an
    // earlier Rustrx process posted (the app and the stand-in take turns)
    function closeInvite(account, roomId) {
        closeNotification(account, roomId)
        var all = standInNote.notifications()
        for (var i = 0; i < all.length; i++) {
            var actions = all[i].remoteActions
            if (actions && actions.length && noteKeyOf(actions[0]) === noteKey(account, roomId))
                all[i].close()
        }
    }
    // the room and account an earlier process's line is for, by its tap's
    // action (before 0.7 it named no account: the first one); "" for others
    function noteKeyOf(first) {
        var args = first.arguments || []
        if (first.method === "openAccountRoom" && args.length === 2) return noteKey(args[0], args[1])
        if (first.method === "openRoomFromNotification" && args.length === 1) return noteKey(0, args[0])
        return ""
    }

    // an incoming call: a notification that rings with the system's VoIP
    // ringtone (lipstick plays its feedback while it is shown), Answer and
    // Decline; it goes when it expires, is answered or declined, the call
    // ends, or the room is opened. A group call's start only notifies.
    // quiet: a classic call in a room whose "Ring me in this room" is off,
    // its line with Answer and Decline as a message's, no ringtone, no page
    property var ringing: ({})
    // The window reads the rings through these: isRinging and
    // elementRingNow through serviceBridge (src/EngineBridge.h, which
    // copies arguments and results), elementRinging as a typed property.
    // No script value of this engine may reach the window's engine or back:
    // a room id of the window's used as a key here went into this engine's
    // identifier table, which then pointed into the window's freed heap
    // when this engine was destroyed after it (the quit-time crash of
    // 0.9.1). A var property or a function of this object read from the
    // window hands over the value or the function itself.
    function isRinging(roomId) { return !!ringing[roomId] }
    readonly property bool elementRinging: {
        var r = ringing
        for (var id in r) if (r[id].ring && r[id].eventId !== "" && !r[id].quiet) return true
        return false
    }
    // the Element Call ring that rings now, [account, roomId, eventId,
    // senderName], or an empty list
    function elementRingNow() {
        for (var id in ringing) {
            var n = ringing[id]
            if (!n.ring || n.eventId === "") continue
            return [String(n.account), String(id), String(n.eventId), String(n.senderName || "")]
        }
        return []
    }
    function ringCall(account, roomId, roomName, senderName, ring, eventId, expiresMs, quiet) {
        takeOverOld()
        stopRinging(roomId)
        var n = ringComponent.createObject(service, { roomId: roomId, eventId: eventId, ring: ring, account: account,
                                                      senderName: senderName, quiet: quiet === true,
                                                      tone: ring ? toneFor(account, roomId, "ring") : "" })
        // who calls and from where stays inside Rustrx when chat names do (Privacy)
        n.summary = !chatDetails
                //: notification title when chat names stay inside Rustrx
                //% "Incoming call"
                ? qsTrId("rustrx-no-call-anonymous")
                : ring
                //: notification title, %1 who calls
                //% "%1 is calling"
                ? qsTrId("rustrx-no-call-ring").arg(senderName)
                //: notification title, %1 the room
                //% "Call in %1"
                : qsTrId("rustrx-no-call-group").arg(roomName)
        n.summary = titled(n.summary, account)
        n.previewSummary = n.summary
        n.body = !chatDetails ? "Rustrx"
                : ring ? roomName
                //: notification body, %1 who started the call
                //% "%1 started a call"
                : qsTrId("rustrx-no-call-started").arg(senderName)
        n.previewBody = n.body
        n.expiry.interval = Math.max(Tunables.ringMinMs, expiresMs)
        n.expiry.start()
        // Answer and Decline only while it rings
        rustrx.noteRinging(account, roomId, eventId, n.expiry.interval)
        n.publish()
        n.startTone()
        var r = ringing
        r[roomId] = n
        ringing = r
        console.log("call: incoming", ring ? "ring" : "notification", "for", expiresMs, "ms")
        // with Rustrx closed: the app starts with the call, its notification
        // up; with "Force Call UI in front" off the ring is the notification only
        rustrx.ringPosted(ring && !n.quiet && cfg.forceCallUi)
    }
    // a volume key while it rings silences it, as in the phone app
    // (VoipPage): the call rings on without a sound. lipstick plays the
    // ringtone (the category's feedback) while the notification is up and
    // stops it only when that goes, so it is closed and posted again in a
    // category without feedback (x-harbour-rustrx.silenced), without a
    // second banner
    function silenceRing(roomId) {
        var n = ringing[roomId]
        if (!n || !n.ring || n.quiet || n.silenced) return
        if (n.adopted) { n.adopted.close(); n.adopted = null }
        else n.close()
        n.silenced = true
        n.replacesId = 0
        noPreview(n)
        n.publish()
        console.log("call: ring silenced by a volume key")
    }
    // unanswered: it expired, the caller gave up or another device of ours
    // declined; false: answered or declined here, or the room opened;
    // undefined: a new ring takes its place
    function stopRinging(roomId, unanswered) {
        var n = ringing[roomId]
        if (!n) return
        // a classic call's (no event id) that nobody took: a missed call,
        // which is then the only notification for it (the author's wish)
        var missed = unanswered === true && n.ring && n.eventId === ""
        if (missed) notifyMissed(n.account, roomId, n.senderName)
        rustrx.noteRingEnded(n.account, roomId)
        n.close()
        if (n.adopted) n.adopted.close()
        n.destroy()
        var r = ringing
        delete r[roomId]
        ringing = r
        if (unanswered === true && !missed) releaseHeld(n.account, roomId)
        else if (unanswered !== undefined) delete heldLines[noteKey(n.account, roomId)]
    }
    // a missed classic call, as the phone app has it: who called, "Missed
    // call", the missed-call icon of its category, quiet; a tap opens the
    // room. One per call, all of a room's closed when the room is opened.
    property var missedNotes: ({})
    function notifyMissed(account, roomId, senderName) {
        takeOverOld()
        // an adopted ring knows no name: the call engine still has it
        if (!senderName && rustrx.voip.roomId === roomId) senderName = rustrx.voip.peerName
        var n = missedComponent.createObject(service, { account: account, roomId: roomId })
        var missed =
                //: notification body (or, while chat names stay inside Rustrx, its title) for a call nobody answered
                //% "Missed call"
                qsTrId("rustrx-la-missed-call")
        // who called stays inside Rustrx when chat names do (Privacy)
        n.summary = chatDetails && senderName ? senderName : missed
        n.summary = titled(n.summary, account)
        n.previewSummary = n.summary
        n.body = chatDetails && senderName ? missed : "Rustrx"
        n.previewBody = n.body
        n.publish()
        keepMissed(noteKey(account, roomId), n)
        console.log("call: missed, account", account)
    }
    function keepMissed(k, n) {
        var all = missedNotes
        all[k] = (all[k] || []).concat([n])
        missedNotes = all
    }
    function closeMissed(account, roomId) {
        var k = noteKey(account, roomId)
        var notes = missedNotes[k]
        if (!notes) return
        for (var i = 0; i < notes.length; i++) {
            notes[i].close()
            // ours are made here; one adopted from an earlier process is not
            if (notes[i].missedHere) notes[i].destroy()
        }
        var all = missedNotes
        delete all[k]
        missedNotes = all
    }
    Component {
        id: missedComponent
        Notification {
            property string roomId
            property int account
            property bool missedHere: true
            appName: "Rustrx"
            // its icon from the category (app_icon), as the phone app's
            category: "x-harbour-rustrx.missed"
            isTransient: false
            remoteActions: [ service.action("default", "openAccountRoom", [ String(account), roomId ]) ]
        }
    }
    // how the classic call that stopped ringing ended
    function voipUnanswered() {
        var why = rustrx.voip.endReason
        return rustrx.voip.state === "idle" && (why === "invite_timeout" || why === "hangup" || why === "replaced"
                || (why === "answered_elsewhere" && rustrx.voip.declinedElsewhere()))
    }
    // a room's message line waits while the room rings (the author's wish):
    // the last one asked for, posted when the ring ends unanswered and the
    // room is still unread, dropped when it was answered or declined here
    // or a missed call stands for it
    property var heldLines: ({})
    function holdsLine(account, roomId) {
        var n = ringing[roomId]
        return !!n && n.account === account
    }
    function releaseHeld(account, roomId) {
        var k = noteKey(account, roomId)
        var held = heldLines[k]
        if (!held) return
        delete heldLines[k]
        var info = rustrx.roomInfoIn(account, roomId)
        // a push-woken process may not know the room yet: posted as it came
        var known = info.unread !== undefined
        if (known && !(info.unread > 0) && !(info.notifications > 0)) return
        console.log("notify: line after a ring, account", account)
        if (held.push) {
            // the pushes that came while it rang count, as without the ring
            roomPending[k] = (roomPending[k] || 0) + held.pushes - 1
            notifyPush(account, roomId, held.eventId, held.roomName, held.senderName, held.body, held.isDm)
        } else notify(account, roomId, held.roomName, known && info.notifications > 0 ? info.notifications : held.count)
    }
    // the call ended before anyone answered (the room's state says nobody is in it)
    Connections {
        target: rustrx.all
        onDataChanged: {
            for (var id in service.ringing) {
                var info = rustrx.roomInfoIn(service.ringing[id].account, id)
                if (!info.in_call && service.ringing[id].seenCall) service.stopRinging(id, true)
                else if (info.in_call) service.ringing[id].seenCall = true
            }
        }
    }

    Component {
        id: ringComponent
        Notification {
            id: ringNote
            property string roomId
            property string eventId
            property bool ring
            // rings without the ringtone (ringCall's quiet)
            property bool quiet
            // a volume key stopped its ringtone (silenceRing)
            property bool silenced
            property int account
            // who calls, for a missed call ("" for one adopted from an earlier process)
            property string senderName
            // the room's state showed the call running once; its end then ends the ring
            property bool seenCall
            // an earlier process's ring this one stands for (adoptRing): it
            // is closed in its place, this one is never posted
            property var adopted
            property Timer expiry: Timer { onTriggered: service.stopRinging(ringNote.roomId, true) }
            // a chosen ringtone ("" the phone's, the category's feedback):
            // played here in ngfd's voip_ringtone event, only its file
            // given, and stopped with the ring; ngfd also stops it at its
            // timeout, the ring's lifetime
            property string tone
            readonly property bool ownTone: ring && !quiet && !silenced && tone !== "" && debugSilentRings.value !== true
            // asked to play before its connection to ngfd is up (a new
            // object's): played once it is
            property bool toneWanted
            property NonGraphicalFeedback toneEvent: NonGraphicalFeedback {
                event: "voip_ringtone"
                properties: [
                    NgfProperty { name: "sound.filename"; value: ringNote.tone },
                    NgfProperty { name: "play.timeout"; value: Math.max(1000, ringNote.expiry.interval) }
                ]
                onConnectedChanged: if (connected && ringNote.toneWanted && ringNote.ownTone) play()
            }
            function startTone() {
                if (!ownTone || doNotDisturb.value === true) return
                toneWanted = true
                if (toneEvent.connected) toneEvent.play()
            }
            onOwnToneChanged: if (!ownTone) { toneWanted = false; toneEvent.stop() }
            Component.onDestruction: toneEvent.stop()
            appName: "Rustrx"
            appIcon: "harbour-rustrx"
            // a ringing call: the VoIP ringtone, the display on
            // (notificationcategories/)
            category: ring && !quiet ? (silenced || debugSilentRings.value === true ? "x-harbour-rustrx.silenced"
                                        : tone !== "" ? "x-harbour-rustrx.ringtone" : "x-harbour-rustrx.call")
                                     : "x-harbour-rustrx.message"
            urgency: ring && !quiet ? Notification.Critical : Notification.Normal
            isTransient: false
            remoteActions: [
                service.action("default", "openAccountRoom", [ String(account), roomId ]),
                //% "Answer"
                service.action("answer", "answerAccountCall", [ String(account), roomId ], qsTrId("rustrx-me-call-answer")),
                //% "Decline"
                service.action("decline", "declineAccountCall", [ String(account), roomId, eventId ], qsTrId("rustrx-me-call-decline"))
            ]
        }
    }

    // a pushed message (a process woken for it): the room's line, as a
    // message seen by the sync would make it; text as Settings has it.
    // provisional: its fetch waits (a missing room key), posted at once
    // without the text and quietly (0.9.4, the author's B5): no preview, so
    // no banner, and the category without feedback, so no sound, light or
    // vibration (lipstick plays a category's feedback at every publish,
    // preview or not: seen on the C2, 12-14). The same event's next call
    // updates that line in place with the message's category and its
    // preview, banner and sound, and adds nothing to its count; a line
    // taken back (retractPush) stays quiet the same way
    property var provisionalPushes: ({})
    function notifyPush(account, roomId, eventId, roomName, senderName, body, isDm, provisional) {
        takeOverOld()
        var k = noteKey(account, roomId)
        var early = provisionalPushes[k]
        var update = !!early && early.eventId === eventId
        if (update) delete provisionalPushes[k]
        if (holdsLine(account, roomId)) {
            var before = heldLines[k]
            heldLines[k] = { push: true, eventId: eventId, roomName: roomName, senderName: senderName,
                             body: body, isDm: isDm, pushes: (before && before.push ? before.pushes : 0) + (update ? 0 : 1) }
            console.log("notify: push held while the room rings, account", account)
            return
        }
        console.log(provisional ? "notify: push, its text to follow, account" : update ? "notify: push, its text, account"
                                : "notify: push, account", account)
        // its text after the quiet line: a fresh line, not that one updated.
        // lipstick showed no banner for the update of a line posted without
        // a preview a moment before, only played its sound (mo, 2026-12-23
        // 13:23, the text 0.78 s after the quiet line, on the home screen);
        // a new notification always gets its banner. The count stays; the
        // old line closes once the new one is up (its closed signal then
        // finds the new line and leaves the count)
        var stale = null
        if (update && roomNotifications[k]) {
            stale = roomNotifications[k]
            delete roomNotifications[k]
        }
        var created = !roomNotifications[k]
        var n = roomNote(account, roomId)
        if (provisional) {
            provisionalPushes[k] = { eventId: eventId, created: created, pending: roomPending[k] || 0,
                                     body: n.body, summary: n.summary }
            n.category = "x-harbour-rustrx.silenced"
        }
        var pending = (roomPending[k] || 0) + (update ? 0 : 1)
        roomPending[k] = pending
        var who = senderName && !isDm && chatDetails ? senderName + ": " : ""
        n.remoteActions = roomActions(account, roomId, eventId)
        n.icon = senderIcon(rustrx.roomInfoIn(account, roomId), eventId)
        n.summary = chatDetails ? roomName : "Rustrx"
        n.body = body && notifyText ? who + body : qsTrId("rustrx-no-new-messages", pending)
        n.summary = titled(n.summary, account)
        if (provisional) {
            noPreview(n)
        } else {
            n.previewSummary = n.summary
            n.previewBody = n.body
        }
        n.itemCount = pending
        publishRoom(n, account, roomId, eventId)
        if (stale) stale.close()
    }
    // a push-woken process leaving while a fetch still waits (30 s after
    // the last push, 2 minutes at the most, main.cpp): its quiet lines
    // once more with the message's category and preview, so the message
    // is alerted late rather than never (0.9.4 B5)
    function alertProvisional() {
        for (var k in provisionalPushes) {
            var early = provisionalPushes[k]
            delete provisionalPushes[k]
            if (!roomNotifications[k]) continue
            var at = k.indexOf("/")
            var account = Number(k.substring(0, at)), roomId = k.substring(at + 1)
            console.log("notify: push, its text did not come, account", account)
            var n = roomNote(account, roomId)
            n.previewSummary = n.summary
            n.previewBody = n.body
            publishRoom(n, account, roomId, early.eventId)
        }
    }
    // the provisional line's event shows nothing once fetched (filtered out
    // by the rules, a call's other event, redacted): the line as it was, or
    // gone when the provisional one made it
    function retractPush(account, roomId, eventId) {
        var k = noteKey(account, roomId)
        var early = provisionalPushes[k]
        if (!early || early.eventId !== eventId) return
        delete provisionalPushes[k]
        console.log("notify: push taken back, account", account)
        if (holdsLine(account, roomId)) {
            var held = heldLines[k]
            if (held && held.push && held.pushes > 0) held.pushes--
            return
        }
        if (early.created) {
            closeNotification(account, roomId)
            return
        }
        var n = roomNotifications[k]
        if (!n) return
        roomPending[k] = early.pending
        n.summary = early.summary
        n.body = early.body
        noPreview(n)
        n.itemCount = early.pending
        n.publish()
    }

    // requests to join: one notification per account, the latest request
    // in it; a tap opens that account's list (0.8 audit: it opened the shown
    // account's, and closed when the shown account had none)
    property var knockNotes: ({})
    // someone new in a room one moderates (Settings > App, on unless
    // switched off; the author's wish): one line per room, its latest
    // newcomer and how many came; a tap opens the room, reading it ends it
    property var joinNotes: ({})
    function notifyJoin(account, roomId, roomName, name) {
        takeOverOld()
        var k = noteKey(account, roomId)
        var n = joinNotes[k]
        if (!n) {
            n = joinComponent.createObject(service, { account: account, roomId: roomId })
            joinNotes[k] = n
        }
        n.count += 1
        //: notification title, %1 the room
        //% "New in %1"
        n.summary = chatDetails ? qsTrId("rustrx-no-join-title").arg(roomName)
                                //% "Someone joined a room you moderate"
                                : qsTrId("rustrx-no-join-hidden")
        n.summary = titled(n.summary, account)
        n.previewSummary = n.summary
        n.body = !chatDetails ? "Rustrx"
                : n.count > 1
                //: %1 the latest newcomer, %n how many joined since
                //% "%1 and others joined (%n)"
                ? qsTrId("rustrx-no-join-many", n.count).arg(name)
                //: %1 who joined
                //% "%1 joined"
                : qsTrId("rustrx-no-join-one").arg(name)
        n.previewBody = n.body
        n.itemCount = n.count
        n.publish()
    }
    function closeJoins(account, roomId) {
        var k = noteKey(account, roomId)
        var n = joinNotes[k]
        if (!n) return
        n.close()
        n.destroy()
        delete joinNotes[k]
    }
    Component {
        id: joinComponent
        Notification {
            property int account
            property string roomId
            property int count
            appName: "Rustrx"
            appIcon: "harbour-rustrx"
            // a quiet line, no vibration: news, not a message
            category: "x-nemo.messaging.im"
            remoteActions: [ service.action("default", "openAccountRoom", [ String(account), roomId ]) ]
        }
    }

    // the debug log posted (LogPost): a line of its own that opens the
    // room it went to; gone once the popup is (transient), as nothing
    // waits there to be read
    function notifyLogPosted(account, roomId) {
        var n = logPostedComponent.createObject(service, { account: account, roomId: roomId })
        //% "Log posted"
        n.summary = qsTrId("rustrx-no-log-posted")
        n.summary = titled(n.summary, account)
        n.previewSummary = n.summary
        //: under "Log posted": where it went; a tap opens that room
        //% "In the Rustrx testing room"
        n.body = qsTrId("rustrx-no-log-posted-where")
        n.previewBody = n.body
        n.publish()
    }
    Component {
        id: logPostedComponent
        Notification {
            property int account
            property string roomId
            appName: "Rustrx"
            appIcon: "harbour-rustrx"
            category: "x-nemo.messaging.im"
            isTransient: true
            remoteActions: [ service.action("default", "openAccountRoom", [ String(account), roomId ]) ]
            onClosed: destroy()
        }
    }

    function notifyKnock(account, roomName, isSpace, name, reason) {
        takeOverOld()
        var n = knockNotes[account]
        if (!n) {
            n = knockComponent.createObject(service, { account: account })
            knockNotes[account] = n
        }
        //: notification title for a request to join
        //% "Request to join"
        n.summary = qsTrId("rustrx-no-knock")
        n.summary = titled(n.summary, account)
        n.previewSummary = n.summary
        n.body = !chatDetails
                //% "Someone asks to join"
                ? qsTrId("rustrx-no-knock-hidden")
                : isSpace
                //: %1 who asks, %2 the space
                //% "%1 asks to join the space %2"
                ? qsTrId("rustrx-no-knock-space").arg(name).arg(roomName)
                //: %1 who asks, %2 the room
                //% "%1 asks to join %2"
                : qsTrId("rustrx-no-knock-room").arg(name).arg(roomName)
        n.previewBody = n.body
        n.itemCount = Math.max(1, rustrx.knockCountIn(account))
        n.publish()
    }
    function closeKnocks(account) {
        var n = knockNotes[account]
        if (!n) return
        n.close()
        n.destroy()
        delete knockNotes[account]
    }
    Component {
        id: knockComponent
        Notification {
            property int account
            appName: "Rustrx"
            appIcon: "harbour-rustrx"
            category: "x-nemo.messaging.im"
            remoteActions: [ service.action("default", "openAccountKnocks", [ String(account) ]) ]
        }
    }

    // another person's verification request (audit NET-6), or any request
    // to an account not shown (0.9.4 F28): a line of its own, by account and
    // flow ("account/flow", as the window keys it); a tap shows that account
    // and opens its page (openAccountVerification), which only the app
    // posts. Like a request to join: a quiet line
    property var verifyNotes: ({})
    function notifyVerification(data) {
        takeOverOld()
        var k = data.account + "/" + data.flow_id
        var n = verifyNotes[k]
        if (!n) {
            n = verifyComponent.createObject(service, { flowId: data.flow_id, account: data.account })
            verifyNotes[k] = n
        }
        n.summary = qsTrId("rustrx-la-verification-request")
        n.summary = titled(n.summary, data.account)
        n.previewSummary = n.summary
        var user = data.other_user || ""
        var name = data.other_user_name || ""
        n.body = !chatDetails
                //% "Someone wants to verify you"
                ? qsTrId("rustrx-no-verify-hidden")
                : name.length
                //: %1 the person's name, %2 their user ID
                //% "%1 (%2) wants to verify you"
                ? qsTrId("rustrx-no-verify-from").arg(name).arg(user)
                //: %1 the person's user ID (no name known)
                //% "%1 wants to verify you"
                : qsTrId("rustrx-no-verify-from-id").arg(user)
        n.previewBody = n.body
        n.itemCount = 1
        n.publish()
    }
    // key: "account/flow"
    function closeVerification(key) {
        var n = verifyNotes[key]
        if (!n) return
        n.close()
        n.destroy()
        delete verifyNotes[key]
    }
    Component {
        id: verifyComponent
        Notification {
            property string flowId
            property int account
            appName: "Rustrx"
            appIcon: "harbour-rustrx"
            category: "x-nemo.messaging.im"
            remoteActions: [ service.action("default", "openAccountVerification", [ String(account), flowId ]) ]
        }
    }

    // a reply from a notification that did not reach the server: said in
    // the room's line, a tap opens the room with the text as its draft
    // (kept: the core added it there)
    function notifyReplyFailed(account, roomId, kept) {
        takeOverOld()
        console.log("notify: reply not sent, account", account)
        var n = roomNote(account, roomId)
        var name = chatDetails ? (rustrx.roomInfoIn(account, roomId).name || "") : ""
        n.remoteActions = [ action("default", "openAccountRoom", [ String(account), roomId ]) ]
        // its only button opens the room
        rustrx.noteClosed(account, roomId)
        n.icon = ""
        n.summary = name.length
                //: notification title, %1 the room
                //% "Your reply to %1 was not sent"
                ? qsTrId("rustrx-no-reply-failed").arg(name)
                //% "Your reply was not sent"
                : qsTrId("rustrx-no-reply-failed-hidden")
        n.summary = titled(n.summary, account)
        n.previewSummary = n.summary
        n.body = kept
                //% "Tap to open the chat, your text is waiting there."
                ? qsTrId("rustrx-no-reply-failed-kept")
                //% "Tap to open the chat."
                : qsTrId("rustrx-no-reply-failed-open")
        n.previewBody = n.body
        n.itemCount = 1
        n.publish()
    }

    // An account logged out here: every line of it goes, also one an earlier
    // process posted, and nothing waits to be posted for it (mo's logout
    // test 2026-12-29: its lines stayed, a tap opened an empty login page)
    function closeAccount(account) {
        takeOverOld()
        var p = account + "/"
        var k, keys = []
        for (k in roomNotifications) if (k.indexOf(p) === 0) keys.push(k.substring(p.length))
        for (var i = 0; i < keys.length; i++) closeNotification(account, keys[i])
        keys = []
        for (k in missedNotes) if (k.indexOf(p) === 0) keys.push(k.substring(p.length))
        for (i = 0; i < keys.length; i++) closeMissed(account, keys[i])
        keys = []
        for (k in joinNotes) if (k.indexOf(p) === 0) keys.push(k.substring(p.length))
        for (i = 0; i < keys.length; i++) closeJoins(account, keys[i])
        keys = []
        for (k in verifyNotes) if (k.indexOf(p) === 0) keys.push(k)
        for (i = 0; i < keys.length; i++) closeVerification(keys[i])
        closeKnocks(account)
        keys = []
        for (k in ringing) if (ringing[k].account === account) keys.push(k)
        for (i = 0; i < keys.length; i++) stopRinging(keys[i], false)
        for (k in roomPending) if (k.indexOf(p) === 0) delete roomPending[k]
        for (k in provisionalPushes) if (k.indexOf(p) === 0) delete provisionalPushes[k]
        for (k in heldLines) if (k.indexOf(p) === 0) delete heldLines[k]
        var all = standInNote.notifications()
        for (i = 0; i < all.length; i++)
            if (accountOfLine(all[i].remoteActions) === account) all[i].close()
    }
    // the account a line's buttons act for, -1 for none; those from before 0.7
    // name none: the first one's (the stand-in's own line has none of these)
    readonly property var oldMethods: ["openRoomFromNotification", "answerCall", "declineCall", "openKnocks", "openVerification",
                                       "markRoomRead", "replyFromNotification", "reactFromNotification"]
    function accountOfLine(actions) {
        for (var i = 0; actions && i < actions.length; i++) {
            var method = actions[i].method || "", args = actions[i].arguments || []
            if (method.indexOf("Account") >= 0 && args.length) return Number(args[0])
            if (oldMethods.indexOf(method) >= 0) return 0
        }
        return -1
    }

    function closeNotification(account, roomId) {
        takeOverOld()
        var k = noteKey(account, roomId)
        delete roomPending[k]
        delete provisionalPushes[k]
        // read meanwhile: nothing left to post after a ring
        delete heldLines[k]
        // also a line an earlier process posted that is gone from the list
        rustrx.noteClosed(account, roomId)
        var n = roomNotifications[k]
        if (!n) return
        n.close()
        delete roomNotifications[k]
        // ours are made here; one adopted from an earlier process is not
        if (n.roomId !== undefined) n.destroy()
    }

    Component {
        id: notificationComponent
        Notification {
            id: roomLine
            property string roomId
            property int account
            appName: "Rustrx"
            appIcon: "harbour-rustrx"
            // our own (notificationcategories/): x-nemo.messaging.im's
            // feedback is sound and light only, Messages vibrates through a
            // preview of its own; this one names both (the QML type has no
            // way to set the hint itself)
            category: "x-harbour-rustrx.message"
            urgency: Notification.Normal
            remoteActions: service.roomActions(account, roomId, "")
            // the room's count goes with its line, not with one replaced by a
            // fresh one (notifyPush), whose close may come after the new line
            onClosed: {
                var k = service.noteKey(account, roomId)
                var now = service.roomNotifications[k]
                if (!now || now === roomLine) delete service.roomPending[k]
            }
        }
    }

    // Background mode: while the phone sleeps the sync is frozen; every five
    // minutes (in the system's shared wake slot) the job wakes it and keeps it
    // awake for a short while, so new messages arrive and notify.
    BackgroundJob {
        id: wakeJob
        enabled: rustrx.background && rustrx.accounts.some(function (a) { return a.logged_in })
        frequency: BackgroundJob.FiveMinutes
        onTriggered: { console.log("background: woken"); wakeHold.restart() }
    }
    Timer { id: wakeHold; interval: Tunables.wakeHoldMs; onTriggered: wakeJob.finished() }

    // the stand-in's line in the events view: tap opens Rustrx, Quit ends it
    Notification {
        id: standInNote
        appName: "Rustrx"
        appIcon: "harbour-rustrx"
        //% "Matrix client is running"
        summary: qsTrId("rustrx-no-background")
        //% "Tap to open Rustrx"
        body: qsTrId("rustrx-no-background-body")
        urgency: Notification.Low
        isTransient: false
        remoteActions: [
            service.action("default", "open"),
            //% "Quit"
            service.action("quit", "quit", null, qsTrId("rustrx-me-quit"))
        ]
        // its Quit is taken over D-Bus only while it is up (NotifyGate::mayQuit)
        onClosed: rustrx.noteStandInLine(false)
    }

    // an earlier process's notifications (the stand-in's, or a killed
    // run's): room lines are taken over, so a new message updates them and
    // opening the room closes them; the stand-in's line goes. Asking for
    // them blocks on the home screen: the window-less processes call this
    // at once, the app after its first frame (main.cpp); a room's line
    // needed before then (every publish) takes them over first, or the takeover
    // would close or adopt a line this process has just posted
    property bool oldTakenOver
    function takeOverOld() {
        if (oldTakenOver) return
        oldTakenOver = true
        rustrx.perf("notes_taken")
        var old = standInNote.notifications()
        // the accounts on this phone: a line of one logged out before
        // (by a Rustrx that left its lines up, or its folder gone) goes
        var here = {}
        for (var a = 0; a < rustrx.accounts.length; a++) here[rustrx.accounts[a].key] = true
        for (var i = 0; i < old.length; i++) {
            var whose = accountOfLine(old[i].remoteActions)
            if (whose >= 0 && !here[whose]) {
                old[i].close()
                continue
            }
            // a missed call's tap opens its room too: kept as one, never a room line
            if (old[i].category === "x-harbour-rustrx.missed") {
                var mk = noteKeyOf(old[i].remoteActions.length ? old[i].remoteActions[0] : {})
                if (mk.length) keepMissed(mk, old[i])
                continue
            }
            // a ring's tap opens its room too: it is a ring first
            var ring = ringOf(old[i].remoteActions)
            if (ring) {
                adoptRing(old[i], ring)
                continue
            }
            var first = old[i].remoteActions.length ? old[i].remoteActions[0] : {}
            var k = noteKeyOf(first)
            if (k.length && !roomNotifications[k]) {
                roomNotifications[k] = old[i]
                if (!rustrx.notesKnown()) adoptButtons(old[i].remoteActions)
            } else {
                old[i].close()
            }
        }
    }
    // an earlier process's ring, by its Answer and Decline (before 0.7
    // they named no account: the first one): { account, roomId, eventId }
    // (a classic call's eventId is ""), null for other lines
    function ringOf(actions) {
        var ring = null, eventId = ""
        for (var i = 0; i < actions.length; i++) {
            var args = actions[i].arguments || []
            var method = actions[i].method
            if (method === "answerAccountCall" && args.length === 2) ring = { account: Number(args[0]), roomId: args[1] }
            else if (method === "answerCall" && args.length === 1) ring = { account: 0, roomId: args[0] }
            else if (method === "declineAccountCall" && args.length === 3) eventId = args[2]
            else if (method === "declineCall" && args.length === 2) eventId = args[1]
        }
        if (ring) ring.eventId = eventId
        return ring
    }
    // a ring the stand-in posted (a call handed over by a launcher tap, a
    // link or another room's tap) rings on as one of this process's own and
    // goes as they do: expired, answered, declined, the call over, the room
    // opened. One that is over or whose room is open goes now.
    function adoptRing(old, ring) {
        var left = rustrx.ringLeftMs(ring.account, ring.roomId)
        var open = rustrx.openRoomId.length > 0 && ring.account === rustrx.accountKey && ring.roomId === rustrx.openRoomId
        if (left <= 0 || open || ringing[ring.roomId]) {
            if (!ringing[ring.roomId]) rustrx.noteRingEnded(ring.account, ring.roomId)
            old.close()
            return
        }
        // a classic call's (no event id) rang quietly when it came as a message's
        // (a ring a volume key silenced stays silent)
        var silenced = old.category === "x-harbour-rustrx.silenced"
        var loud = old.category === "x-harbour-rustrx.call" || old.category === "x-harbour-rustrx.ringtone" || silenced
        var classic = ring.eventId === ""
        var n = ringComponent.createObject(service, { roomId: ring.roomId, eventId: ring.eventId, account: ring.account,
                                                      ring: loud || classic, quiet: !loud && classic, adopted: old,
                                                      silenced: silenced,
                                                      // only a ring that played a chosen tone plays it on: one
                                                      // ringing with the phone's goes on with lipstick's
                                                      tone: old.category === "x-harbour-rustrx.ringtone" ? toneFor(ring.account, ring.roomId, "ring") : "" })
        n.expiry.interval = left
        n.expiry.start()
        // the earlier process's own tone went with it (ngfd forgets a
        // client that leaves the bus; at worst its timeout ends it): this
        // one plays on
        n.startTone()
        var r = ringing
        r[ring.roomId] = n
        ringing = r
        console.log("call: ring taken over from an earlier process, for", left, "ms")
    }
    // the first run of a Rustrx that keeps the list: lines posted before
    // the update keep their buttons
    function adoptButtons(actions) {
        var room = null, eventId = "", emoji = []
        for (var i = 0; i < actions.length; i++) {
            var args = actions[i].arguments || []
            if ((actions[i].method === "markAccountRoomRead" || actions[i].method === "replyFromAccountNotification") && args.length >= 2)
                room = { account: Number(args[0]), roomId: args[1] }
            else if (actions[i].method === "reactFromAccountNotification" && args.length === 4) {
                eventId = args[2]
                emoji.push(args[3])
            }
        }
        if (room) rustrx.notePosted(room.account, room.roomId, eventId, emoji)
    }

    Component.onCompleted: {
        // before its own line, which would be taken for an old one
        if (rustrx.standIn) takeOverOld()
        // the line can be switched off (Settings); the stand-in runs either way
        if (rustrx.standIn && cfg.showBackgroundLine) {
            standInNote.publish()
            rustrx.noteStandInLine(true)
        }
    }
}
