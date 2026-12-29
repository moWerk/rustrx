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
import Sailfish.Pickers 1.0
import "../commands.js" as Commands
import "../emoticons.js" as Emoticons
import "../effects.js" as Effects
import "../completion.js" as Completion
import "../emoji-names.js" as EmojiNames

// The text field with its emoji and Send buttons, and the line above it
// for a reply, an edit or a text reaction in progress. Used by the room
// and by a thread. The page places the emoji picker and moves the focus.
Column {
    id: composer

    property string roomId
    // in a thread: its root message; "" in the room
    property string rootId
    // the draft is kept per room (and restored around an edit or a reaction)
    property bool drafts
    // typing notices go out while typing
    property bool typing
    // the image packs (the room's): the custom emoji a message uses go along
    property var packs: []
    // the emoji picker is open: the button shows it
    property bool emojiOpen
    // why sending waits, said instead of sending (the text stays): restricted
    // mode's hold after someone's identity changed (RoomPage); "" sends
    property string held: ""
    // the messages Up edits from (a hardware keyboard): the room's timeline
    // or the thread's
    property var timeline

    property alias placeholderText: input.placeholderText
    property alias label: input.label
    property alias labelVisible: input.labelVisible
    property alias autoScroll: input.autoScrollEnabled
    property alias field: input
    readonly property string text: input.text

    // "", "reply", "edit" or "react"; targetId and targetText are the message
    property string mode: ""
    property string targetId
    property string targetText
    // what the line over the field names when it is not targetText: a
    // caption being added shows the file's name (the author, 12-07)
    property string targetShown
    // the field holds the user's own text (an edit or a reaction is not a draft)
    readonly property bool holdsDraft: mode === "" || mode === "reply"
    readonly property bool hasDraft: holdsDraft && input.text.trim().length > 0
    // text put in by code: no typing notice, no draft save
    property bool restoring

    // the room offers the photo or video just taken (the pill above the
    // field; the room page turns it on)
    property bool offersNewMedia
    // that photo or video: {path, video}, or null
    property var newMedia: null

    signal emojiClicked()
    // a message or command went out (the room page then shows the newest
    // messages again, where it showed a date's)
    signal messageSent()

    // the custom emoji a text uses, shortcode to address, for its HTML
    function emotesIn(text) {
        var out = {}
        if (text.indexOf(":") < 0) return out
        for (var i = 0; i < packs.length; i++) {
            for (var j = 0; j < packs[i].images.length; j++) {
                var img = packs[i].images[j]
                if (img.emoticon && out[img.shortcode] === undefined && text.indexOf(":" + img.shortcode + ":") >= 0)
                    out[img.shortcode] = img.mxc
            }
        }
        return out
    }

    width: parent.width
    // what the commands and "@room" may here (app.roomMay): a thread opened
    // on its own (a notification) asks, the room's page asks as it opens;
    // and the camera's new photo or video, looked for as the room opens
    Component.onCompleted: {
        if (rootId.length && !app.roomSettingsById[app.roomSettingsKey(roomId)])
            rustrx.command({ cmd: "room_settings", room_id: roomId })
        checkNewMedia()
    }

    function put(t) {
        restoring = true
        input.text = t
        restoring = false
    }
    // the draft is noted before the field takes something else
    function stash() {
        if (drafts && holdsDraft) rustrx.setDraft(roomId, input.text, rootId)
    }

    function reply(id, text) {
        if (!holdsDraft) cancel()
        mode = "reply"; targetId = id; targetText = text; targetShown = ""
    }
    function edit(id, text, shown) {
        stash()
        mode = "edit"; targetId = id; targetText = text; targetShown = shown || ""
        put(text)
        input.cursorPosition = text.length
    }
    // a text reaction; the draft waits meanwhile
    function react(id, text) {
        stash()
        mode = "react"; targetId = id; targetText = text; targetShown = ""
        put("")
    }
    // drop the reply, edit or reaction; the draft comes back after an edit
    // or a reaction, a reply keeps what is typed
    function cancel() {
        // a reply dropped is not the message the @room countdown was for
        if (roomCountdown && remorse.active) remorse.cancel()
        var back = !holdsDraft
        restoring = true
        mode = ""; targetId = ""; targetText = ""; targetShown = ""
        if (back) input.text = drafts ? rustrx.draft(roomId, rootId) : ""
        restoring = false
    }

    // at the cursor (an emoji is typing, so it counts as such)
    function insert(str) {
        var at = input.cursorPosition
        var t = input.text
        input.text = t.slice(0, at) + str + t.slice(at)
        input.cursorPosition = at + str.length
    }

    // the camera's newest photo or video, when it is from the last minute and
    // was not sent or dismissed yet; looked at on opening the room, on coming
    // to the front, and every Tunables.newMediaCheckMs while offered
    function checkNewMedia() {
        if (!offersNewMedia) { newMedia = null; return }
        var m = rustrx.newCameraMedia()
        newMedia = m.path && m.path !== app.newMediaGone ? m : null
    }
    // the last look before it goes (ConfirmSendPage): the room, the photo or
    // video, this field's text as its caption, Send and "Add more"
    function openNewMedia() {
        if (!newMedia) return
        var info = rustrx.roomInfoIn(rustrx.accountKey, roomId) || {}
        pageStack.push(Qt.resolvedUrl("../pages/ConfirmSendPage.qml"), {
            account: rustrx.accountKey, roomId: roomId, roomName: info.name || "",
            avatarPath: info.avatar_path || "", avatarVersion: info.avatar_v || 0,
            files: [newMedia.path], text: holdsDraft ? input.text.trim() : "",
            composer: composer, addMore: true
        })
    }
    // sent from there: not offered again, here or in another room
    function newMediaSent(path) {
        app.newMediaGone = path
        if (newMedia && newMedia.path === path) newMedia = null
    }
    function dropNewMedia() {
        if (newMedia) app.newMediaGone = newMedia.path
        newMedia = null
    }
    onOffersNewMediaChanged: checkNewMedia()
    Connections {
        target: Qt.application
        onActiveChanged: if (Qt.application.active) composer.checkNewMedia()
    }
    Timer {
        interval: Tunables.newMediaCheckMs
        repeat: true
        running: !!composer.newMedia && Qt.application.active
        onTriggered: composer.checkNewMedia()
    }

    // whatever is in the composer, taken out of it
    function takeCaption() {
        if (!holdsDraft) return ""
        var t = input.text.trim()
        put("")
        if (drafts) rustrx.setDraft(roomId, "", rootId)
        return t
    }

    // the message being replied to, the reply given up here: it goes with
    // something else (a voice message)
    function takeReply() {
        if (mode !== "reply") return ""
        var id = targetId
        mode = ""; targetId = ""; targetText = ""
        return id
    }

    // on leaving: the draft, and an unsaved edit kept for the next visit
    // (it was lost; 0.8 audit)
    function saveDraft() {
        var key = app.editDraftKey(roomId, rootId)
        if (mode === "edit" && input.text !== targetText)
            app.editDrafts[key] = { id: targetId, original: targetText, shown: targetShown, text: input.text }
        else
            delete app.editDrafts[key]
        if (drafts && holdsDraft) rustrx.setDraft(roomId, input.text, rootId)
    }
    // an edit left unsaved here comes back as it was; the draft stays in
    // the store for after it
    function restoreEdit() {
        var key = app.editDraftKey(roomId, rootId)
        var e = app.editDrafts[key]
        if (!e) return false
        delete app.editDrafts[key]
        mode = "edit"; targetId = e.id; targetText = e.original; targetShown = e.shown || ""
        put(e.text)
        return true
    }

    function send() {
        // the word the keyboard is still composing (underlined) is not in
        // text yet: it is committed first, or it went missing from the
        // message or the edit (projectmoon, issue #2)
        if (input.activeFocus)
            Qt.inputMethod.commit()
        var text = input.text.trim()
        if (text.length === 0) return
        if (held.length) {
            Notices.show(held)
            return
        }
        // "/react <text>" while replying reacts to that message (as in nheko);
        // in the room only, as before
        var command = rootId.length ? null : text.match(/^\/react\s+([\s\S]+)$/)
        if (command && mode === "reply") {
            rustrx.command({ cmd: "react", room_id: roomId, event_id: targetId, key: command[1].trim() })
            put("")
            if (drafts) rustrx.setDraft(roomId, "", rootId)
            mode = ""; targetId = ""; targetText = ""; targetShown = ""
            input.forceActiveFocus()
            return
        }
        if (mode === "react") {
            rustrx.command({ cmd: "react", room_id: roomId, event_id: targetId, key: text })
            cancel()
            input.forceActiveFocus()
            return
        }
        if (mode === "edit") {
            if (text !== targetText)
                rustrx.command({ cmd: "edit", room_id: roomId, event_id: targetId, body: text,
                                 emotes: emotesIn(text), mentions: mentionsIn(text), rooms: roomsIn(text) })
            cancel()
            input.forceActiveFocus()
            return
        }
        // slash commands (commands.js); an unknown one is not sent, "//"
        // sends a "/". A command the user may not use here, or one without
        // what it needs, stays in the field
        var c = Commands.parse(text, picked, app.settings.sendMarkdown)
        if (c.unknown) {
            //: %1 the command typed, e.g. /home
            //% "%1 is no command. Start with // to send it as text."
            Notices.show(qsTrId("rustrx-no-unknown-command").arg(c.unknown), Notice.Short)
            return
        }
        if (c.usage) {
            Notices.show(usageText(c))
            return
        }
        var named = /^\/([a-z]+)/i.exec(text)
        var entry = named ? Commands.command(named[1].toLowerCase()) : null
        if (entry && !offered(entry)) {
            Notices.show(qsTrId("rustrx-no-err-forbidden"), Notice.Short)
            return
        }
        // a chat effect without text: Element's emote, its emoji after the
        // words, which other clients play (effects.js)
        if (c.effectFallback) c = { send: effectFallbackText(c.effectFallback), markdown: false, emote: true }
        if (c.send !== undefined) {
            // a mention of the whole room asks first, where it notifies it
            if (Commands.mentionsRoom(c.send) && notifiesRoom()) {
                var self = composer, core = rustrx, room = roomId, root = rootId
                var body = c.send, replyTo = mode === "reply" ? targetId : ""
                var opts = { markdown: c.markdown, emote: c.emote, notice: !!c.notice, effect: c.effect || "", mentions: mentionsIn(body), rooms: roomsIn(body) }
                var emotes = emotesIn(body)
                // the countdown stops once the text changes (TextArea below)
                roomCountdown = true
                //: a message with @room is about to go out; tapping stops it
                //% "Notifying everyone in the room"
                remorse.execute(qsTrId("rustrx-re-notify-room"), function () {
                    core.sendText(room, body, replyTo, emotes, root, opts)
                    core.setDraft(room, "", root)
                    // the page may be gone (a remorse runs out early as it goes)
                    try { self.roomCountdown = false; self.sent() } catch (e) {}
                })
                return
            }
            rustrx.sendText(roomId, c.send, mode === "reply" ? targetId : "", emotesIn(c.send), rootId,
                            { markdown: c.markdown, emote: c.emote, notice: !!c.notice, effect: c.effect || "",
                              mentions: mentionsIn(c.send), rooms: roomsIn(c.send) })
        } else if (!runCommand(c)) {
            return
        }
        sent()
    }

    // the field after a message or command went: empty, no reply, no typing
    function sent() {
        picked = []
        pickedRooms = []
        put("")
        if (drafts) rustrx.setDraft(roomId, "", rootId)
        mode = ""; targetId = ""; targetText = ""; targetShown = ""
        if (typing) {
            typingTimer.stop()
            if (app.sendTyping) rustrx.command({ cmd: "typing", room_id: roomId, typing: false })
        }
        input.forceActiveFocus()
        messageSent()
    }

    // the room's settings (room_settings), {} until they are there
    function roomSettings() {
        return app.roomSettingsById[app.roomSettingsKey(roomId)] || ({})
    }
    // a command the user may use here: one the room's power levels allow
    // (allowed until the room's settings are there; the server decides
    // then); "/react" only while replying in the room
    function offered(entry) {
        if (entry.reply) return mode === "reply" && rootId.length === 0
        return (entry.thread !== false || rootId.length === 0)
                && (!entry.may || app.roomMay(roomId)[entry.may] !== false)
    }
    // "@room" notifies: a group, and the user may notify the room
    function notifiesRoom() {
        return app.roomMay(roomId).notify_room === true && rustrx.roomInfo(roomId).is_dm !== true
    }
    // a person's power level: not above one's own (as UserPage offers), and
    // one's own lowered only after a remorse, as there
    function setLevel(user, level) {
        var own = roomSettings().own_level
        own = own === "infinite" ? 100 : (own || 0)
        if (level > own) {
            Notices.show(qsTrId("rustrx-no-err-forbidden"), Notice.Short)
            return false
        }
        var core = rustrx, room = roomId
        if (user === rustrx.userId && level < own) {
            roomCountdown = false
            remorse.execute(qsTrId("rustrx-re-self-demote"), function () {
                core.command({ cmd: "set_user_level", room_id: room, user_id: user, level: level })
            })
        } else {
            core.command({ cmd: "set_user_level", room_id: room, user_id: user, level: level })
        }
        return true
    }
    // a parsed command that is no message (commands.js), through the core
    // commands the pages use; false: not done, the text stays
    function runCommand(c) {
        var core = rustrx, room = roomId, nav = app
        // not oneself, as the person's page offers neither
        if ((c.msg || c.ignore || c.unignore || c.verify || c.deleteRecent) === rustrx.userId) {
            Notices.show(qsTrId("rustrx-no-err-forbidden"), Notice.Short)
            return false
        }
        if (c.topic !== undefined) core.command({ cmd: "set_room_topic", room_id: room, topic: c.topic })
        else if (c.roomname) core.command({ cmd: "set_room_name", room_id: room, name: c.roomname })
        else if (c.roomnick) core.command({ cmd: "set_own_room_name", room_id: room, name: c.roomnick })
        else if (c.nick) core.command({ cmd: "set_display_name", name: c.nick })
        // a typed ID: its profile looked up first (InviteUnknownDialog)
        else if (c.invite) core.command({ cmd: "invite", room_id: room, user_id: c.invite, check: true })
        else if (c.join) app.openMatrixUri("https://matrix.to/#/" + c.join)
        else if (c.whois) pageStack.push(Qt.resolvedUrl("../pages/UserPage.qml"), { userId: c.whois, roomId: room })
        // as JoinPage's "Ask to join" asks; "knocked" says it went
        else if (c.knock) {
            knockSent = true
            core.command({ cmd: "knock", room_or_alias: c.knock, reason: c.reason })
        }
        // the gallery, as the pictures' own places offer it (PictureChoice)
        else if (c.picture) pageStack.push(picturePicker, { kind: c.picture })
        else if (c.jumptodate !== undefined) jumpToDate(c.jumptodate)
        // the person's page's Verify (verification_request: its page opens)
        else if (c.verify) core.command({ cmd: "verify_user", user_id: c.verify })
        // Room info's "New room key" (its answer: roomKeyDiscarded below)
        else if (c.discardSession) { keyDiscardAsked = true; core.command({ cmd: "discard_room_key", room_id: room }) }
        // Settings > Privacy's "Block all invitations"
        else if (c.blockInvites !== undefined) {
            core.command({ cmd: "set_invite_rules", block: c.blockInvites })
            Notices.show(c.blockInvites
                         //: after /blockinvites: the server is asked to turn every invitation away
                         //% "Asking your server to block all invitations"
                         ? qsTrId("rustrx-no-blocking-invites")
                         //: after /allowinvites: the server is asked to let invitations through again
                         //% "Asking your server to let invitations through"
                         : qsTrId("rustrx-no-allowing-invites"), Notice.Short)
        }
        // the room page's "Server access"
        else if (c.acl) pageStack.push(Qt.resolvedUrl("../pages/ServerAclPage.qml"), { roomId: room, settings: roomSettings() })
        // the person's page's "Remove their recent messages", after a countdown
        else if (c.deleteRecent) {
            var gone = { cmd: "redact_recent", room_id: room, user_id: c.deleteRecent }
            if (c.reason.length) gone.reason = c.reason
            roomCountdown = false
            //: the countdown of /delete: a person's recent messages are about to be removed
            //% "Removing their recent messages"
            remorse.execute(qsTrId("rustrx-re-redact-recent"), function () { core.command(gone) })
        }
        else if (c.kick || c.ban || c.unban) {
            var act = c.kick ? "kick" : c.ban ? "ban" : "unban"
            var m = { cmd: act, room_id: room, user_id: c[act] }
            if (c.reason.length) m.reason = c.reason
            core.command(m)
        }
        else if (c.op) return setLevel(c.op, c.level === null ? 50 : c.level)
        else if (c.deop) return setLevel(c.deop, (roomSettings().levels || {}).users_default || 0)
        // the direct chat opens as the UI's "Direct chat" does, the text
        // waiting in its field (harbour-rustrx.qml onDmReady)
        else if (c.msg) {
            app.pendingDmText = c.text
            app.pendingDm = true
            core.command({ cmd: "create_dm", user_id: c.msg })
        }
        // with the same remorse as the room's page and the members list
        else if (c.leave) {
            roomCountdown = false
            //% "Leaving"
            remorse.execute(qsTrId("rustrx-re-leaving"), function () {
                core.command({ cmd: "leave_room", room_id: room })
                nav.backToList()
            })
        }
        else if (c.ignore || c.unignore) {
            var uid = c.ignore || c.unignore, ignoring = !!c.ignore
            roomCountdown = false
            remorse.execute(ignoring ? qsTrId("rustrx-re-ignoring") : qsTrId("rustrx-re-unignoring"), function () {
                core.command({ cmd: ignoring ? "ignore_user" : "unignore_user", user_id: uid })
            })
        }
        return true
    }
    // a /discardsession sent: Room info's words once the key is gone
    property bool keyDiscardAsked
    Connections {
        target: composer.keyDiscardAsked ? rustrx : null
        onRoomKeyDiscarded: if (roomId === composer.roomId) {
            composer.keyDiscardAsked = false
            Notices.show(qsTrId("rustrx-no-room-key-discarded"), Notice.Short)
        }
    }
    // a /knock sent: the core's answer shows (JoinPage's words)
    property bool knockSent
    Connections {
        target: composer.knockSent ? rustrx : null
        onKnocked: {
            composer.knockSent = false
            Notices.show(qsTrId("rustrx-la-asked"))
        }
    }
    // /myavatar, /myroomavatar, /roomavatar: the picture goes where the
    // settings, the room page and its "My picture in this room" put it
    property Component picturePicker: Component {
        ImagePickerPage {
            property string kind
            title: kind === "own" ? qsTrId("rustrx-he-own-picture")
                   : kind === "room" ? qsTrId("rustrx-he-room-picture") : qsTrId("rustrx-la-own-room-picture")
            onSelectedContentPropertiesChanged: {
                var path = selectedContentProperties.filePath
                if (!path) return
                if (kind === "own") {
                    rustrx.setOwnAvatar(path)
                    Notices.show(qsTrId("rustrx-no-own-picture"), Notice.Short)
                } else if (kind === "room") {
                    rustrx.setRoomAvatar(composer.roomId, path)
                    Notices.show(qsTrId("rustrx-no-room-picture"), Notice.Short)
                } else {
                    rustrx.setOwnRoomAvatar(composer.roomId, path)
                    Notices.show(qsTrId("rustrx-no-own-room-picture"), Notice.Short)
                }
            }
        }
    }
    // /jumptodate: the room page's jump (RoomInfoPage's "Jump to a date"),
    // its date picker when no date was given
    function jumpToDate(day) {
        var r = app.roomPageOf(composer.roomId)
        if (!r) return
        if (day > 0) { r.dateJump = day; return }
        var obj = pageStack.animatorPush("Sailfish.Silica.DatePickerDialog",
                                         { date: new Date(), acceptDestination: r, acceptDestinationAction: PageStackAction.Pop })
        obj.pageCompleted.connect(function (dialog) {
            dialog.accepted.connect(function () {
                r.dateJump = new Date(dialog.year, dialog.month - 1, dialog.day).getTime()
            })
        })
    }

    // what a command without its argument needs
    // what a chat effect's command sends without text, Element's words
    // with the effect's emoji after them, outside the translated text so a
    // translation never loses what other clients play
    function effectFallbackText(name) {
        var words = ""
        switch (name) {
        //: sent as an emote (/me) by /confetti without text, the emoji follows
        //% "sends confetti"
        case "confetti": words = qsTrId("rustrx-la-fx-sends-confetti"); break
        //: sent as an emote (/me) by /fireworks without text, the emoji follows
        //% "sends fireworks"
        case "fireworks": words = qsTrId("rustrx-la-fx-sends-fireworks"); break
        //: sent as an emote (/me) by /hearts without text, the emoji follows
        //% "sends hearts"
        case "hearts": words = qsTrId("rustrx-la-fx-sends-hearts"); break
        //: sent as an emote (/me) by /rainfall without text, the emoji follows
        //% "sends rainfall"
        case "rainfall": words = qsTrId("rustrx-la-fx-sends-rainfall"); break
        //: sent as an emote (/me) by /snowfall without text, the emoji follows
        //% "sends snowfall"
        case "snowfall": words = qsTrId("rustrx-la-fx-sends-snowfall"); break
        //: sent as an emote (/me) by /spaceinvaders without text, the emoji follows
        //% "sends space invaders"
        case "spaceinvaders": words = qsTrId("rustrx-la-fx-sends-spaceinvaders"); break
        }
        return words + " " + Effects.named(name).fallback
    }

    function usageText(c) {
        switch (c.needs) {
        case "user":
            //: %1 the command typed, e.g. /kick
            //% "%1 needs a person after it: a Matrix ID like @name:example.org, or a name picked with @."
            return qsTrId("rustrx-no-command-needs-user").arg(c.usage)
        case "room":
            //: %1 the command typed, e.g. /join
            //% "%1 needs a room address after it, like #room:example.org."
            return qsTrId("rustrx-no-command-needs-room").arg(c.usage)
        case "level":
            //: %1 the command typed, /op
            //% "%1 takes a person, then a power level as a number, like 50."
            return qsTrId("rustrx-no-command-needs-level").arg(c.usage)
        case "date":
            //: %1 the command typed, /jumptodate; the date's form stays as it is (year-month-day)
            //% "%1 takes a date like 2026-01-31, or nothing to pick one."
            return qsTrId("rustrx-no-command-needs-date").arg(c.usage)
        }
        //: %1 the command typed, e.g. /me
        //% "%1 needs a text after it."
        return qsTrId("rustrx-no-command-needs-text").arg(c.usage)
    }

    // "Quote" in a message's menu: the message as a quote at the cursor,
    // the way Element does (commands.js quote); not into an edit or a
    // text reaction
    function quote(sender, body) {
        if (!holdsDraft) cancel()
        // a word still composing goes in first, so the quote stands after it
        if (input.inputMethodComposing) Qt.inputMethod.commit()
        var at = input.cursorPosition
        insert(Commands.quote(sender, body, input.text.slice(0, at)))
    }

    // the countdowns of "@room", /leave, /ignore and lowering one's own
    // level; Silica moves it to the top of the page as it runs
    Item {
        width: parent.width
        height: 0
        RemorsePopup {
            id: remorse
            onCanceled: composer.roomCountdown = false
        }
    }
    // the countdown running is the one for "@room"
    property bool roomCountdown

    Timer {
        id: typingTimer
        interval: Tunables.typingIdleMs
        onTriggered: if (composer.typing && app.sendTyping) rustrx.command({ cmd: "typing", room_id: composer.roomId, typing: false })
    }
    // the draft comes from the store as the room opens, after the field is
    // there: it goes in unless the user has begun typing already
    Connections {
        target: rustrx
        onDraftLoaded: {
            if (!composer.drafts || roomId !== composer.roomId || threadRoot !== composer.rootId || !composer.holdsDraft) return
            if (input.text.length === 0 && text.length > 0) composer.put(text)
        }
    }

    // the draft is written once typing pauses, not per keystroke
    Timer {
        id: draftSave
        interval: Tunables.typingDebounceMs
        onTriggered: if (composer.drafts && composer.holdsDraft) rustrx.setDraft(composer.roomId, input.text, composer.rootId)
    }

    // @mentions: "@" and some letters list the room's members that match
    // (and @room); a tap writes the name, and the message makes it a pill
    // and mentions that person (the core's with_mentions)
    property var members: []
    property bool membersAsked
    property var picked: []
    readonly property string mentionQuery: {
        if (!input.activeFocus || mode === "edit" || mode === "react") return ""
        var m = /(?:^|\s)@([^\s@:]*)$/.exec(beforeCursor)
        return m ? m[1] : ""
    }
    readonly property bool mentioning: input.activeFocus && /(?:^|\s)@[^\s@:]*$/.test(beforeCursor)
    onMentioningChanged: if (mentioning && !membersAsked) {
        membersAsked = true
        rustrx.command({ cmd: "room_members", room_id: roomId })
    }
    onRoomIdChanged: { members = []; membersAsked = false; picked = []; pickedRooms = [] }
    Connections {
        target: rustrx
        // mentions offer only those in the room (the list has the invited and
        // banned too); only once asked, so a list the info page asked for is
        // not held twice
        onMembers: if (composer.membersAsked && roomId === composer.roomId) composer.members = members.filter(function (m) { return !m.membership || m.membership === "join" })
    }
    function suggestions() {
        if (commandQuery !== null) return commandSuggestions()
        if (emojiQuery !== null) return emojiSuggestions()
        if (roomQuery !== null) return roomSuggestions()
        if (!mentioning) return []
        var q = mentionQuery.toLowerCase(), out = []
        if ("room".indexOf(q) === 0)
            //% "Everyone in the room"
            out.push({ user_id: "", name: "@room", info: qsTrId("rustrx-la-mention-room") })
        for (var i = 0; i < members.length && out.length < Tunables.mentionSuggestions; i++) {
            var m = members[i]
            if (m.user_id === rustrx.userId) continue
            var name = m.name || m.user_id
            if (q.length && name.toLowerCase().indexOf(q) < 0 && m.user_id.toLowerCase().indexOf(q) < 0) continue
            out.push({ user_id: m.user_id, name: name, info: m.user_id })
        }
        return out
    }
    function pickMention(s) {
        var cursor = input.cursorPosition
        var start = input.text.slice(0, cursor).lastIndexOf("@")
        if (start < 0) return
        var name = s.user_id.length ? s.name : "@room"
        input.text = input.text.slice(0, start) + name + " " + input.text.slice(cursor)
        input.cursorPosition = start + name.length + 1
        if (s.user_id.length) addPicked(s.user_id, name)
    }
    function addPicked(userId, name) {
        var p = picked.slice()
        p.push({ user_id: userId, name: name })
        picked = p
    }
    // a tap on a sender's name: that person mentioned at the cursor, as the
    // "@" list does it. A text reaction is no message: it goes first; an
    // edit keeps the mention (an edit sends its mentions too)
    function mention(userId, name) {
        if (!userId.length || !name.length) return
        if (mode === "react") cancel()
        // a word still composing goes in first, so the name stands after it
        if (input.inputMethodComposing) Qt.inputMethod.commit()
        var r = Completion.mentionAt(input.text, input.cursorPosition, name)
        input.text = r.text
        input.cursorPosition = r.cursor
        addPicked(userId, name)
    }
    // the picked people whose names are still in the text
    function mentionsIn(text) {
        return Completion.stillIn(text, picked)
    }
    // the chips over the field (0.9.3 B1): one per person mentioned
    readonly property var mentionChips: Completion.chips(input.text, picked)
    // a chip's x: the person's name out of the text, as one unit, and
    // out of the picked ones (typing the name again is no mention then)
    function unmention(userId, name) {
        if (input.inputMethodComposing) Qt.inputMethod.commit()
        var r = Completion.removeMention(input.text, name, input.cursorPosition)
        dropPicked(userId)
        lastText = r.text
        input.text = r.text
        input.cursorPosition = r.cursor
    }
    function dropPicked(userId) {
        picked = picked.filter(function (p) { return p.user_id !== userId })
    }
    // the text before the last change: a Backspace into a mentioned name
    // takes the whole name (Completion.deletedInto)
    property string lastText
    function mentionEdited() {
        var old = lastText
        lastText = input.text
        if (!picked.length || input.inputMethodComposing || restoring) return
        var r = Completion.deletedInto(old, input.text, picked)
        if (!r) return
        // still mentioned where the name stands again elsewhere
        if (!Completion.places(r.text, r.name).length) dropPicked(r.user_id)
        lastText = r.text
        input.text = r.text
        input.cursorPosition = r.cursor
    }

    // ":" and two letters list the emoji whose name has them (the packs'
    // custom emoji by shortcode first, then Unicode's names); a tap puts
    // the emoji in. Not for a text reaction (a custom one would be its
    // shortcode as text)
    // with the word the keyboard is still composing (Completion.typedBefore)
    readonly property string beforeCursor: input.activeFocus ? Completion.typedBefore(input.text, input._editor.text, input.cursorPosition) : ""
    readonly property var emojiQuery: mode === "react" ? null : Completion.emojiQuery(beforeCursor)
    // a custom emoji's picture arrived: the list asks again
    property int emoteTick
    Connections {
        target: rustrx
        onEmoteReady: if (composer.emojiQuery !== null) composer.emoteTick++
    }
    function emojiSuggestions() {
        var tick = emoteTick
        var found = Completion.emojiMatches(emojiQuery, EmojiNames.text, packs, Tunables.emojiSuggestions)
        var out = []
        for (var i = 0; i < found.length; i++) {
            var f = found[i]
            var unicode = f.emoji !== undefined
            var picture = unicode ? rustrx.emojiUrl(f.emoji) : rustrx.emotePath(f.mxc)
            // the line: the emoji (its picture, else itself or its
            // shortcode until the picture is there), then its name
            out.push({ kind: "emoji", emoji: f, name: unicode ? f.emoji : f.name,
                       info: unicode || picture ? f.name : "", picture: picture })
        }
        return out
    }

    // "#" and some letters list the account's rooms whose name or address
    // has them; a tap writes the address (else the name), and the message
    // links it to the room (the core's with_room_pills). The rooms are read
    // once as "#" is typed, not per letter
    property var pickedRooms: []
    property var roomRows: []
    readonly property var roomQuery: mode === "react" ? null : Completion.roomQuery(beforeCursor)
    onRoomQueryChanged: {
        if (roomQuery === null) { if (roomRows.length) roomRows = []; return }
        if (roomRows.length) return
        var rows = [], list = rustrx.targets
        for (var i = 0; i < list.count; i++) {
            var r = list.get(i)
            // rooms only: a chat with one person is not linked
            if (!r.is_dm && !r.is_space) rows.push({ room_id: r.room_id, name: r.name || "", alias: r.alias || "" })
        }
        roomRows = rows
    }
    function roomSuggestions() {
        var found = Completion.roomMatches(roomQuery, roomRows, Tunables.mentionSuggestions)
        var out = []
        for (var i = 0; i < found.length; i++)
            out.push({ kind: "room", room: found[i], name: found[i].text, info: found[i].info || found[i].name })
        return out
    }
    function roomsIn(text) {
        return Completion.stillIn(text, pickedRooms)
    }

    // "/" at the start lists the commands that match, each with what it
    // does, those the user may use here; a tap writes the command. Not in
    // an edit or a text reaction, which run no commands
    readonly property var commandQuery: mode === "edit" || mode === "react" ? null : Completion.commandQuery(beforeCursor)
    function commandText(name) {
        switch (name) {
        //% "Manage which servers may take part"
        case "acl": return qsTrId("rustrx-la-cmd-acl")
        //% "Let invitations through again"
        case "allowinvites": return qsTrId("rustrx-la-cmd-allowinvites")
        //% "Ban someone from the room"
        case "ban": return qsTrId("rustrx-la-cmd-ban")
        //% "Block all invitations"
        case "blockinvites": return qsTrId("rustrx-la-cmd-blockinvites")
        //% "Use a new key for your next message here"
        case "discardsession": return qsTrId("rustrx-la-cmd-discardsession")
        case "cmark":
        //% "Send with markdown"
        case "md": return qsTrId("rustrx-la-cmd-md")
        //% "Remove someone's recent messages"
        case "delete": return qsTrId("rustrx-la-cmd-delete")
        //% "Take back an invitation"
        case "disinvite": return qsTrId("rustrx-la-cmd-disinvite")
        //% "Send with confetti"
        case "confetti": return qsTrId("rustrx-la-cmd-confetti")
        //% "Send with fireworks"
        case "fireworks": return qsTrId("rustrx-la-cmd-fireworks")
        //% "Send with hearts"
        case "hearts": return qsTrId("rustrx-la-cmd-hearts")
        //% "Send with rainfall"
        case "rainfall": return qsTrId("rustrx-la-cmd-rainfall")
        //% "Send with snowfall"
        case "snowfall": return qsTrId("rustrx-la-cmd-snowfall")
        //% "Send with space invaders"
        case "spaceinvaders": return qsTrId("rustrx-la-cmd-spaceinvaders")
        //% "Take someone's role away"
        case "deop": return qsTrId("rustrx-la-cmd-deop")
        //% "Ignore a person"
        case "ignore": return qsTrId("rustrx-la-cmd-ignore")
        //% "Invite someone to the room"
        case "invite": return qsTrId("rustrx-la-cmd-invite")
        //% "Join a room by its address"
        case "join": return qsTrId("rustrx-la-cmd-join")
        case "jumptodate": return qsTrId("rustrx-bt-jump-to-date")
        //% "Remove someone from the room"
        case "kick": return qsTrId("rustrx-la-cmd-kick")
        //% "Ask to join a room by its address"
        case "knock": return qsTrId("rustrx-la-cmd-knock")
        //% "Leave this room"
        case "leave": return qsTrId("rustrx-la-cmd-leave")
        //: %1 a text face, e.g. ( ͡° ͜ʖ ͡°)
        //% "Your text, then %1"
        case "lenny": return qsTrId("rustrx-la-cmd-face").arg(Commands.lenny)
        //% "Say what you are doing"
        case "me": return qsTrId("rustrx-la-cmd-me")
        case "query":
        case "startdm":
        //% "Start a direct chat with someone"
        case "msg": return qsTrId("rustrx-la-cmd-msg")
        //% "Change your picture"
        case "myavatar": return qsTrId("rustrx-la-cmd-myavatar")
        //% "Change your picture in this room"
        case "myroomavatar": return qsTrId("rustrx-la-cmd-myroomavatar")
        //% "Send as a notice, as bots do"
        case "notice": return qsTrId("rustrx-la-cmd-notice")
        //% "Change your display name in this room"
        case "myroomnick": return qsTrId("rustrx-la-cmd-roomnick")
        //% "Change your display name"
        case "nick": return qsTrId("rustrx-la-cmd-nick")
        //% "Give someone a power level"
        case "op": return qsTrId("rustrx-la-cmd-op")
        //% "Send without markdown"
        case "plain": return qsTrId("rustrx-la-cmd-plain")
        //% "React with text to the message"
        case "react": return qsTrId("rustrx-la-cmd-react")
        //% "Change the room's picture"
        case "roomavatar": return qsTrId("rustrx-la-cmd-roomavatar")
        //% "Rename the room"
        case "roomname": return qsTrId("rustrx-la-cmd-roomname")
        case "shrug": return qsTrId("rustrx-la-cmd-face").arg(Commands.shrug)
        //% "Send covered until tapped"
        case "spoiler": return qsTrId("rustrx-la-cmd-spoiler")
        case "tableflip": return qsTrId("rustrx-la-cmd-face").arg(Commands.tableflip)
        //% "Change the room's topic"
        case "topic": return qsTrId("rustrx-la-cmd-topic")
        //% "Lift someone's ban"
        case "unban": return qsTrId("rustrx-la-cmd-unban")
        case "unflip": return qsTrId("rustrx-la-cmd-face").arg(Commands.unflip)
        //% "Stop ignoring a person"
        case "unignore": return qsTrId("rustrx-la-cmd-unignore")
        //% "Verify a person"
        case "verify": return qsTrId("rustrx-la-cmd-verify")
        //% "Show a person's details"
        case "whois": return qsTrId("rustrx-la-cmd-whois")
        }
        return ""
    }
    function commandSuggestions() {
        var found = Completion.commandMatches(commandQuery, Commands.table, function (c) { return composer.offered(c) }, Commands.table.length)
        var out = []
        for (var i = 0; i < found.length; i++)
            out.push({ kind: "command", command: found[i].name, name: "/" + found[i].name, info: commandText(found[i].name) })
        return out
    }

    // what was typed from its trigger (":", "#", "/") to the cursor, replaced
    function replaceTyped(trigger, str) {
        var cursor = input.cursorPosition
        var start = input.text.slice(0, cursor).lastIndexOf(trigger)
        if (start < 0) return
        input.text = input.text.slice(0, start) + str + " " + input.text.slice(cursor)
        input.cursorPosition = start + str.length + 1
    }
    function pickSuggestion(s) {
        // the word being composed goes into the text first, so the cursor
        // stands after it and the replacement takes it along
        if (input.inputMethodComposing) Qt.inputMethod.commit()
        if (s.kind === "command") {
            replaceTyped("/", "/" + s.command)
        } else if (s.kind === "emoji") {
            replaceTyped(":", Completion.emojiText(s.emoji))
        } else if (s.kind === "room") {
            replaceTyped("#", s.room.text)
            var p = pickedRooms.slice()
            p.push({ room_id: s.room.room_id, name: s.room.text })
            pickedRooms = p
        } else {
            pickMention(s)
        }
    }

    // Up in an empty field (a hardware keyboard): the newest own message
    // its menu could edit, as in nheko and Element
    function editLast() {
        if (!timeline) return
        var row = timeline.rowLastEditable()
        if (row < 0) return
        var m = timeline.get(row)
        edit(m.event_id, m.body || "")
    }
    // the slide-out keyboard's keys (src/ComposerKeys.h): which one sends
    // (App > Chat view), Up edits
    ComposerKeys {
        target: input._editor
        sendKey: app.settings.sendKey
        slideOpen: keyboardSlide.open
        upEdits: input.text.length === 0 && composer.mode === "" && !input.inputMethodComposing
        onSendPressed: composer.send()
        onNewlinePressed: composer.insert("\n")
        onEditLastPressed: composer.editLast()
    }
    // the suggestions; a long list (the "/" commands) scrolls, at most
    // Tunables.suggestionRowsShown rows high (the author)
    SilicaFlickable {
        width: parent.width
        height: Math.min(suggestionColumn.height, Theme.itemSizeSmall * Tunables.suggestionRowsShown)
        contentHeight: suggestionColumn.height
        clip: true
        interactive: contentHeight > height
        VerticalScrollDecorator { }
    Column {
        id: suggestionColumn
        width: parent.width
        Repeater {
            model: composer.suggestions()
            BackgroundItem {
                width: parent.width
                height: Theme.itemSizeSmall
                onClicked: composer.pickSuggestion(modelData)
                // an emoji's picture (Twemoji's, or the custom emoji's) in
                // place of its name, where it has one
                Image {
                    id: suggestionPicture
                    visible: !!modelData.picture
                    x: Theme.horizontalPageMargin
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.iconSizeSmall
                    height: width
                    sourceSize.height: height
                    fillMode: Image.PreserveAspectFit
                    source: modelData.picture || ""
                }
                Label {
                    id: mentionName
                    x: Theme.horizontalPageMargin
                    anchors.verticalCenter: parent.verticalCenter
                    opacity: suggestionPicture.visible ? 0 : 1
                    width: suggestionPicture.visible ? suggestionPicture.width : Math.min(implicitWidth, parent.width / 2)
                    truncationMode: TruncationMode.Fade
                    // a person in their colour, as in the chat
                    color: highlighted ? Theme.highlightColor : app.personColour(modelData.user_id || "") || Theme.primaryColor
                    text: modelData.name
                }
                Label {
                    anchors { left: mentionName.right; leftMargin: Theme.paddingMedium; right: parent.right
                              rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                    truncationMode: TruncationMode.Fade
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                    text: modelData.info
                }
            }
        }
    }
    }

    // a photo or video just taken: a pill in the look of the room's unread
    // pill opens its last look before sending (ConfirmSendPage), its cross
    // on the right drops it (the author, 12-19)
    Item {
        visible: !!composer.newMedia
        width: parent.width
        height: visible ? newMediaPill.height + Theme.paddingSmall : 0
        BackgroundItem {
            id: newMediaPill
            anchors.horizontalCenter: parent.horizontalCenter
            width: newMediaLabel.implicitWidth + newMediaCross.width + Theme.paddingLarge + Theme.paddingSmall
            height: newMediaLabel.implicitHeight + Theme.paddingMedium
            onClicked: composer.openNewMedia()
            Rectangle {
                anchors.fill: parent
                radius: height / 2
                color: Theme.rgba(Theme.highlightBackgroundColor, Theme.opacityHigh)
            }
            Label {
                id: newMediaLabel
                x: Theme.paddingLarge
                anchors.verticalCenter: parent.verticalCenter
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.primaryColor
                text: composer.newMedia && composer.newMedia.video
                      //: the pill above the message field that sends the video just taken with the camera
                      //% "Share new video"
                      ? qsTrId("rustrx-bt-share-new-video")
                      //: the pill above the message field that sends the photo just taken with the camera
                      //% "Share new photo"
                      : qsTrId("rustrx-bt-share-new-photo")
            }
            MouseArea {
                id: newMediaCross
                anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
                width: crossIcon.width + Theme.paddingLarge
                onClicked: composer.dropNewMedia()
                Image {
                    id: crossIcon
                    anchors.centerIn: parent
                    source: "image://theme/icon-s-clear-opaque-cross?" + Theme.primaryColor
                }
            }
        }
    }

    // the message replied to, edited or reacted to: tap it or the clear
    // button to drop it
    Item {
        visible: composer.mode !== ""
        width: parent.width
        height: visible ? Theme.itemSizeExtraSmall : 0
        Label {
            x: Theme.horizontalPageMargin
            width: parent.width - x - clearLine.width
            anchors.verticalCenter: parent.verticalCenter
            truncationMode: TruncationMode.Fade
            font.pixelSize: Theme.fontSizeSmall
            color: Theme.secondaryHighlightColor
            maximumLineCount: 1
            readonly property string quoted: (composer.targetShown || composer.targetText).replace(/\s+/g, " ")
            text: composer.mode === "edit"
                  //: %1 the original text
                  //% "Editing: %1"
                  ? qsTrId("rustrx-la-editing").arg(quoted)
                  : composer.mode === "react"
                  //: %1 the message reacted to
                  //% "Reacting to: %1"
                  ? qsTrId("rustrx-la-reacting-to").arg(quoted)
                  //: %1 the quoted text
                  //% "Replying to: %1"
                  : qsTrId("rustrx-la-replying-to").arg(quoted)
            MouseArea { anchors.fill: parent; onClicked: composer.cancel() }
        }
        IconButton {
            id: clearLine
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            icon.source: "image://theme/icon-m-clear"
            onClicked: composer.cancel()
        }
    }

    // the people this message mentions (0.9.3 B1, nheko's chips): each a
    // chip with the name in the person's colour and a small x; a tap takes
    // the mention out, the name with it. @room is no chip (the warning
    // before sending covers it)
    Flow {
        id: chipRow
        visible: composer.mentionChips.length > 0
        x: Theme.horizontalPageMargin
        width: parent.width - 2 * x
        height: visible ? implicitHeight + Theme.paddingSmall : 0
        spacing: Theme.paddingSmall
        Repeater {
            model: composer.mentionChips
            BackgroundItem {
                id: chip
                width: chipName.width + chipCross.width + Theme.paddingMedium + Theme.paddingSmall
                height: Theme.itemSizeExtraSmall * 0.75
                highlightedColor: "transparent"
                onClicked: composer.unmention(modelData.user_id, modelData.name)
                Rectangle {
                    anchors.fill: parent
                    radius: height / 2
                    color: Theme.rgba(chip.highlighted ? Theme.highlightBackgroundColor : Theme.primaryColor,
                                      chip.highlighted ? Theme.highlightBackgroundOpacity : 0.1)
                }
                Label {
                    id: chipName
                    x: Theme.paddingMedium
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, chipRow.width - chipCross.width - 2 * Theme.paddingMedium)
                    truncationMode: TruncationMode.Fade
                    font.pixelSize: Theme.fontSizeSmall
                    color: chip.highlighted ? Theme.highlightColor : app.personColour(modelData.user_id) || Theme.primaryColor
                    text: modelData.name
                }
                Image {
                    id: chipCross
                    anchors { left: chipName.right; verticalCenter: parent.verticalCenter }
                    source: "image://theme/icon-s-clear-opaque-cross?" + (chip.highlighted ? Theme.highlightColor : Theme.secondaryColor)
                }
            }
        }
    }

    // the text field's underline, from the top of the row: Silica draws it
    // _bottomMargin above the field's bottom (TextBase.qml). Send and the
    // emoji button rest their labels' bottoms on it (the author, 12-02:
    // in line with the hairline, a margin to the keyboard below)
    readonly property real underlineY: Math.round(input.height - input._bottomMargin)

    Row {
        width: parent.width

        // the emoji picker; the page decides what a tap does
        BackgroundItem {
            id: emojiButton
            width: Theme.itemSizeSmall
            height: Math.max(input.height, Theme.itemSizeSmall)
            onClicked: composer.emojiClicked()
            // its bottom on the text field's underline, as Send (the author, 12-02)
            Label {
                anchors.horizontalCenter: parent.horizontalCenter
                y: composer.underlineY - height
                text: "🙂"
                font.pixelSize: Theme.fontSizeLarge
                opacity: emojiButton.highlighted || composer.emojiOpen ? 1.0 : Theme.opacityHigh
            }
        }

        TextArea {
            id: input
            width: parent.width - emojiButton.width - sendButton.width
            // the chat's text size (Settings > App > Chat view)
            font.pixelSize: Math.round(Theme.fontSizeMedium * app.chatScale)
            // the emoji button holds the page margin
            textLeftMargin: Theme.paddingSmall
            // a tap on Send (or anywhere else) must not take the focus and
            // close the keyboard, as in Jolla's Messages
            focusOutBehavior: FocusBehavior.KeepFocus
            Component.onCompleted: if (!composer.restoreEdit() && composer.drafts) composer.put(rustrx.draft(composer.roomId, composer.rootId))
            onTextChanged: {
                composer.mentionEdited()
                if (!composer.restoring && app.settings.emojiReplace) emoticonCheck.restart()
                if (composer.restoring || !composer.holdsDraft) return
                // a changed message is not the one the @room countdown was for
                if (composer.roomCountdown && remorse.active) remorse.cancel()
                if (composer.drafts) draftSave.restart()
                if (!composer.typing || text.length === 0 || !app.sendTyping) return
                if (!typingTimer.running)
                    rustrx.command({ cmd: "typing", room_id: composer.roomId, typing: true })
                typingTimer.restart()
            }
        }

        // "Replace emoticons with emoji" (Settings > App): ":)" and a space
        // become "🙂 " (emoticons.js), once the change is through
        Timer {
            id: emoticonCheck
            interval: 0
            onTriggered: {
                if (input.inputMethodComposing) return
                var r = Emoticons.replaced(input.text, input.cursorPosition)
                if (!r) return
                input.text = r.text
                input.cursorPosition = r.cursor
            }
        }

        // a text button, as in Jolla's Messages
        BackgroundItem {
            id: sendButton
            width: Math.max(Theme.itemSizeLarge, sendLabel.implicitWidth + 2 * Theme.paddingLarge)
            height: Math.max(input.height, Theme.itemSizeSmall)
            onClicked: composer.send()
            // the label's bottom rests on the text field's underline, whatever
            // the field's height (the author, 12-02: hard anchored)
            Label {
                id: sendLabel
                anchors.horizontalCenter: parent.horizontalCenter
                y: composer.underlineY - height
                //% "React"
                text: composer.mode === "react" ? qsTrId("rustrx-bt-react")
                //% "Save"
                    : composer.mode === "edit" ? qsTrId("rustrx-bt-save")
                //% "Send"
                    : qsTrId("rustrx-bt-send")
                color: input.text.trim().length === 0 ? Theme.secondaryColor
                     : sendButton.highlighted ? Theme.highlightColor : Theme.primaryColor
            }
        }
    }
}
