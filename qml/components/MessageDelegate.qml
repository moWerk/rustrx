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
import QtMultimedia 5.6
import Sailfish.Silica 1.0
import "../code-blocks.js" as CodeBlocks
import "../linkpreview.js" as LinkPreview
import "../live-share.js" as Live
import "../markup.js" as Markup
import "../message-details.js" as Details
import "../menu-order.js" as MenuOrder
import "../read-markers.js" as ReadMarkers
import "../row-runs.js" as RowRuns
import "../selection.js" as Selection
import "../sender-colours.js" as SenderColours
import "../voice.js" as Voice

// One timeline row: a date divider, a read marker, or an event. An event is
// a bubble, own messages at the right in the highlight colour, others at the
// left under the sender's name; membership and state changes are a line.
// In a group room each run of one sender's messages starts with their
// picture and name in their colour (sender-colours.js); a direct chat
// shows neither.
ListItem {
    // not "item": inside a Loader's component that name is the Loader's own property
    id: msg
    width: ListView.view.width
    // closer to the next message of the same run (the list's spacing only)
    contentHeight: runHidden ? 0 : loader.height + (tightBelow ? 0 : Theme.paddingSmall)
    menu: isEvent && !selecting && !readOnly && !removedLine ? contextMenu : null
    enabled: isEvent && !runHidden

    // a left room's history (RoomPage.readOnly): no menu, no reacting or voting
    property bool readOnly
    // several messages being chosen (SelectPage): a tap anywhere on the
    // row chooses it or lets it go, nothing in it opens
    property bool selecting
    property bool selected
    signal toggleSelected()
    // read where asked (the menu, the choice), not by every row
    function selectable() {
        return Selection.selectable({ kind: model.kind, event_id: model.event_id, send_state: model.send_state, type: msgType })
    }

    property string roomId
    signal reply(string eventId, string text)
    signal edit(string eventId, string text, string shown)
    // "Quote": the sender's name and the text, for the text field
    signal quoteMessage(string sender, string text)
    signal resend(string txnId)
    // "more" in the reactions: the room's emoji picker, for this message
    signal reactMore(string eventId, string text)
    // this message's thread: open it (and type into it, from the menu)
    signal openThread(string eventId, bool compose)
    // a tap on the reply's quote: to the message it answers
    signal jumpTo(string eventId)
    // a tap on the sender's name: a mention of them in the text field
    signal mentionSender(string userId, string name)
    // a tap shows the message's details in place of its time line, a
    // second tap the time again (Jolla Messages' pattern); several may be
    // open. Kept by the delegate only: a row that leaves the list's cache
    // and comes back is closed, as in Jolla Messages, and so is a room left
    property bool showDetails
    signal turnDetails()
    readonly property string rowId: model.id || ""
    onRowIdChanged: { showDetails = false; unfolded = false }
    // shown for a moment when the chat jumped here
    property bool flash
    // its highlight still fading out
    property bool flashFading
    // shown in a thread's page: no thread of its own there
    property bool inThread
    // for the text selection's header (the More page)
    property string roomName
    // a thread's root: how many replies and the latest
    readonly property var threadSummary: model.thread ? model.thread : null
    // replies none of our read receipts reaches yet (the core's check:
    // read in another client counts too)
    readonly property bool threadUnread: !!threadSummary && !inThread && threadSummary.unread === true

    readonly property bool isEvent: model.kind === "event"
    readonly property bool own: model.is_own === true
    // own messages from this row on are read (TimelineModel's
    // othersReadFrom, -1: none; a list without one, the More… page's: none)
    readonly property int readFrom: {
        var m = msg.ListView.view ? msg.ListView.view.model : null
        return m && m.othersReadFrom !== undefined ? m.othersReadFrom : -1
    }

    // the chat's text size (Settings > App > Chat view, app.chatScale) on
    // Theme's sizes, for every text in the bubble and its details
    readonly property int fontTiny: Math.round(Theme.fontSizeTiny * app.chatScale)
    readonly property int fontExtraSmall: Math.round(Theme.fontSizeExtraSmall * app.chatScale)
    readonly property int fontSmall: Math.round(Theme.fontSizeSmall * app.chatScale)
    readonly property int fontMedium: Math.round(Theme.fontSizeMedium * app.chatScale)
    readonly property real padSmall: Math.round(Theme.paddingSmall * app.chatScale)

    // "group" (the room page of a room that is no direct chat), "direct",
    // or "" where the page does not say (the More… page, SelectPage): the
    // name as before, no pictures
    property string chatKind
    // a group's sender cues: the name in the person's colour and the
    // picture, on the first message of each run of theirs only
    readonly property bool senderCues: chatKind === "group" && isEvent && !plainLine
    readonly property string senderColour: senderCues ? SenderColours.colourOf(model.sender || "", app.senderColours) : ""
    // the sender's colour wherever their name shows, in every room (the
    // author, 12-03: one colour per person everywhere)
    readonly property string personColour: app.personColour(model.sender || "")
    // the read by names in their people's colours (time line, details)
    readonly property bool readByText: ReadMarkers.showsText(app.showReadBy, app.settings.readMarkers) && !!model.read_by && model.read_by.length > 0
    readonly property string readByNames: model.read_by ? SenderColours.styledNames(model.read_by, model.read_by_ids, app.senderColours) : ""
    // a run: one sender's messages one after another, no day, state line
    // or unread line between them, none more than SenderColours.runGapMs
    // after the one before (rows newest first: index + 1 is the older).
    // The count: an older page or a new message changes the neighbours
    function runNeighbour(row) {
        var v = msg.ListView.view
        return v && v.model && v.model.runRow && row >= 0 ? v.model.runRow(row) : null
    }
    readonly property var runSelf: ({ kind: model.kind, sender: model.sender, type: model.type, ts: model.ts })
    // a run of removed messages is one line (row-runs.js): its newest row
    // says how many, the others are hidden
    readonly property var removedRun: {
        if (model.kind !== "event" || model.type !== "redacted") return null
        var v = msg.ListView.view
        // the neighbours may become removed messages without the count changing
        if (v && v.model && v.model.revision !== undefined) v.model.revision
        return RowRuns.removedRun(index, runNeighbour)
    }
    readonly property bool runHidden: removedRun !== null && removedRun.count > 1 && !removedRun.shown
    readonly property bool removedLine: removedRun !== null && removedRun.count > 1 && removedRun.shown
    // "N hours later" above a message more than an hour after the one
    // before it on the same day (nheko's)
    readonly property int gapHours: {
        if (!isEvent || runHidden) return 0
        var v = msg.ListView.view
        if (v) v.count
        return RowRuns.gapHours(runSelf, function (i) { return runNeighbour(index + i) })
    }
    // a long message folded to Tunables.foldLines lines, "Show more" opens it
    property bool unfolded
    readonly property bool runFirst: {
        if (!senderCues) return true
        var v = msg.ListView.view
        if (v) v.count
        return !SenderColours.continues(runNeighbour(index + 1), runSelf)
    }
    readonly property bool tightBelow: {
        if (!senderCues) return false
        var v = msg.ListView.view
        if (v) v.count
        return SenderColours.continues(runSelf, runNeighbour(index - 1))
    }
    // a picture whose bytes are none Rustrx draws (JPEG, PNG, GIF, WebP)
    // is a file row (audit UC2)
    readonly property string shownPicture: model.thumb_path || model.media_path || ""
    readonly property bool notPicture: (model.type === "image" || model.type === "sticker")
                                       && shownPicture.length > 0 && !rustrx.isPicture(shownPicture)
    readonly property string msgType: notPicture ? "file" : (model.type || "text")
    // state changes and membership: one quiet line, no bubble
    readonly property bool plainLine: msgType === "membership" || msgType === "state"
    readonly property bool isMedia: msgType === "image" || msgType === "video" || msgType === "sticker"
    readonly property bool isFile: msgType === "file" || msgType === "audio"
    // several pictures or videos in one message (MSC4274): a grid (GalleryGrid)
    readonly property bool isGallery: msgType === "gallery"
    // one text colour for every message, own ones and mentions too (the
    // author, 12-05); the highlight only while pressed
    readonly property color mainColor: highlighted ? Theme.highlightColor : Theme.primaryColor
    // a message that mentions us (or a keyword rule): its bar
    readonly property bool mention: model.highlight === true && !own
    // its bar in front of the text, though not in a reply: there the line
    // belongs to the quote above (a reply to us always counts as a mention)
    readonly property bool mentionBar: mention && !replyTo
    readonly property color dimColor: own ? Theme.secondaryHighlightColor : Theme.secondaryColor
    // captured here: inside the Repeater, `model` would name the Repeater's own property
    readonly property var reactionList: model.reactions ? model.reactions : []
    // read once here: each read of a role asks the model again
    readonly property string htmlText: model.html || ""
    // too long to draw safely (audit UC1): the model's mark (TimelineModel::kTooLong)
    readonly property bool tooLongToShow: htmlText === "<rustrx-too-long>"
    // code blocks in the text (TimelineModel's marks): drawn by MessageText
    readonly property bool codeShown: (msgType === "text" || msgType === "notice")
                                      && CodeBlocks.marked(htmlText.length ? htmlText : (model.body_html || ""))
    // inline code only: the Label draws it as RichText (code-blocks.js)
    readonly property bool codeInline: !codeShown && app.codeRich && CodeBlocks.rich(htmlText)
    // the message with its spoilers shown, once the reader tapped one
    property string spoilersShown
    // opened once, they stay open when the row scrolls back into view (audit D2)
    function syncSpoilers() {
        var m = msg.ListView.view ? msg.ListView.view.model : null
        spoilersShown = m && htmlText.length && m.spoilersOpen(index) ? m.spoilersShown(index) : ""
    }
    onHtmlTextChanged: syncSpoilers()
    // inline code's look in RichText (CodeBlocks.richText), as MessageText's
    function codeLook() {
        return { link: String(Theme.secondaryHighlightColor), background: String(Tunables.codeBackground),
                 colour: String(Tunables.codeColour), font: Tunables.codeFont, size: fontExtraSmall }
    }
    // a tap on a link in the text: a covered spoiler shows, the rest opens
    function linkTapped(link) {
        if (link === "rustrx:spoiler") spoilersShown = msg.ListView.view.model.spoilersShown(index)
        // a text that names another address than the link: asked first (audit UC8)
        else app.openLinkAsked(link, msg.ListView.view ? msg.ListView.view.model.linkHosts(index, link) : ({}))
    }
    readonly property var replyTo: model.reply_to ? model.reply_to : null
    // the custom emoji in the message and its reactions ({ url, shortcode });
    // only the menu asks, finding them is a scan of the message
    function emoteList() { return model.emotes ? model.emotes : [] }
    // what the menu's entries and the "More…" page need, copied: the row
    // can go while the page is open. rows: how many lines each entry
    // (menu-order.js) makes for this message, 0 where it is not offered
    function moreInfo() {
        var body = model.body || ""
        var may = app.roomMay(roomId)
        // the entries that were the More… page's only: for a sent message
        var sent = !failed && msg.eventId.length > 0
        var link = sent && canAct
        var emotes = sent ? emoteList() : []
        // the body is the caption where there is one (the core's caption())
        var hasCaption = !!(model.caption && model.caption.length)
        // what can carry a caption (a voice message is talk: none added)
        var captionable = sent && (msgType === "image" || msgType === "video" || msgType === "file" || msgType === "audio")
        var mayEdit = own && model.editable === true
        var picture = !failed && (msgType === "image" || msgType === "sticker") && !notPicture
                      ? String(model.media_path || model.thumb_path || "") : ""
        var info = {
            roomId: roomId, roomName: roomName, eventId: msg.eventId, rowId: model.id || "",
            sender: model.sender_name || model.sender || "", body: body, replyBody: replyBody,
            // what Forward's confirm view shows: a file by its name, a
            // picture by its thumbnail
            msgType: msgType, filename: model.filename || "",
            thumb: notPicture ? "" : model.thumb_path || (msgType === "image" ? (model.media_path || "") : ""),
            // what Edit starts from: the text, or the caption (none: empty,
            // not the file's name the body is then)
            editText: captionable ? (hasCaption ? body : "") : body,
            captioned: hasCaption,
            // a caption being added: the line over the field names the file
            editShown: captionable && !hasCaption ? String(model.filename || body) : "",
            // a poll's Edit opens the poll's page with it
            poll: msgType === "poll" ? { question: body, answers: (model.answers || []).map(function (a) { return a.text }),
                                         multiple: (model.max_selections || 1) > 1, disclosed: model.disclosed !== false } : null,
            emotes: emotes,
            // the picture on this phone, for Make custom emoji: the whole
            // one where it was opened, else its thumbnail
            picturePath: picture,
            removeOther: !own,
            pinned: app.roomPinned(roomId).indexOf(msg.eventId) >= 0,
            rows: {
                reply: canAct && !failed && !cancellable ? 1 : 0,
                thread: canAct && !failed && !inThread && !model.thread_root ? 1 : 0,
                // a text; one's own picture's, video's or file's caption, to
                // change or add; one's own poll before anyone voted (the
                // core's editable: open, no votes)
                edit: mayEdit && (msgType === "text" || msgType === "emote" || msgType === "notice"
                      || (captionable && (hasCaption || !voice)) || (sent && msgType === "poll")) ? 1 : 0,
                // the caption taken away: the file shows by its name again
                uncaption: mayEdit && captionable && hasCaption ? 1 : 0,
                // what it read before, for a message that shows "edited"
                history: sent && model.edited === true ? 1 : 0,
                // one's own poll while it is open
                endpoll: own && sent && msgType === "poll" && !pollEnded ? 1 : 0,
                // a text message's words, as Edit takes them
                quote: canAct && !failed && body.length > 0 && (msgType === "text" || msgType === "emote" || msgType === "notice") ? 1 : 0,
                // a picture's or file's caption or name too
                copy: body.length > 0 ? 1 : 0,
                // (a file still on its way has no event to save from yet)
                save: (isMedia || isFile) && sent ? 1 : 0,
                select: sent && !inThread ? 1 : 0,
                // several at once (SelectPage, the room's timeline)
                selectmany: !inThread && selectable() ? 1 : 0,
                link: link ? 1 : 0,
                forward: link ? 1 : 0,
                emoji: emotes.length,
                makeemoji: picture.length > 0 ? 1 : 0,
                // the picture as an image on the clipboard (Copy picture)
                copypicture: picture.length > 0 && !spoilerCovered ? 1 : 0,
                source: sent ? 1 : 0,
                pin: link && may.pin === true ? 1 : 0,
                report: link && !own ? 1 : 0,
                // one's own, or as a moderator anyone's (the room's power levels)
                remove: sent && msgType !== "redacted" && isEvent && (own || may.redact_other === true) ? 1 : 0
            }
        }
        return info
    }
    // the entries the menu has room for below its reactions: Sailfish menu
    // items are Theme.itemSizeSmall high (Silica MenuItem), and a menu
    // taller than the chat cannot be seen whole (the list keeps it in view
    // only as far as it fits); one line is kept for "More…". Never fewer
    // than the four the menu always had, so a short chat (landscape, the
    // keyboard up) leaves the default menu as it was
    function menuRoom(fixedLines) {
        var v = msg.ListView.view
        var lines = v ? Math.floor(v.height / Theme.itemSizeSmall) : 0
        return Math.max(4, lines - fixedLines - 1)
    }
    // an entry of the menu, or of the More… page for those the row does
    function runEntry(key, emote, info, actions) {
        switch (key) {
        case "reply":
            msg.reply(model.event_id, (model.sender_name || model.sender) + ": " + replyBody)
            break
        case "thread":
            var id = msg.eventId
            msg.closeMenu()
            msg.openThread(id, true)
            break
        case "edit":
            if (msgType === "poll") actions.run(key, info, emote, null)
            else msg.edit(model.event_id, info.editText, info.editShown)
            break
        case "quote":
            msg.quoteMessage(model.sender_name || model.sender || "", model.body || "")
            break
        case "save":
            saveMedia()
            break
        case "remove":
            if (info.removeOther) { actions.run(key, info, emote, null); break }
            var room = info.roomId, eid = info.eventId, core = rustrx
            //% "Removing"
            msg.remorseAction(qsTrId("rustrx-re-removing"), function () {
                core.command({ cmd: "redact", room_id: room, event_id: eid })
            })
            break
        default:
            actions.run(key, info, emote, null)
        }
    }
    readonly property string eventId: model.event_id || ""
    readonly property bool failed: model.send_state === "failed"
    // the server takes no file this large: sending again cannot help
    readonly property bool tooLarge: failed && model.send_error === "too_large"
    // the key requests before it got no answer (keys/claim, the key share)
    readonly property bool encryptionFailed: failed && model.send_error === "encryption"
    // refused by the room-key strategy (the core's session.rs, the author's
    // 12-07): a person we verified has a new identity, or a device they did
    // not verify; the menu opens their page (model.send_error_users)
    readonly property bool identityChanged: failed && model.send_error === "identity"
    readonly property bool unsignedDevice: failed && model.send_error === "unsigned_device"
    // restricted mode: this phone is not verified (or the account has no
    // cross-signing), so nothing encrypted goes out; the menu verifies it
    readonly property bool unverifiedPhone: failed && model.send_error === "unverified_phone"
    readonly property string refusedFor: (identityChanged || unsignedDevice) && model.send_error_users && model.send_error_users.length
                                         ? model.send_error_users[0] : ""
    // those unsigned devices ({user_id, device_id}, the core's send_problem)
    // the menu's Block offers; one's own left out: the core blocks no own
    // device (they are removed on Settings > Account > Devices)
    readonly property var blockable: {
        var out = [], all = unsignedDevice && model.send_error_devices ? model.send_error_devices : []
        for (var i = 0; i < all.length; i++)
            if (all[i].user_id && all[i].device_id && all[i].user_id !== model.sender) out.push(all[i])
        return out
    }
    // every device the send was refused for ({user_id, device_id}), one's
    // own included (Send anyway)
    readonly property var refusedDevices: unsignedDevice && model.send_error_devices ? model.send_error_devices : []
    // refused only for devices of one's own (another session of this
    // account, an old login or a bridge's): the text says so, and the menu
    // opens the own devices instead of someone's page (#11, kempertom)
    readonly property bool ownDevicesOnly: {
        if (!refusedDevices.length) return false
        for (var i = 0; i < refusedDevices.length; i++)
            if (refusedDevices[i].user_id !== model.sender) return false
        return true
    }
    // Send anyway (the author, 2026-12-26, #11): the user accepts sending
    // to those unverified devices; after the row's remorse the core trusts
    // them by that choice (LocalTrust "ignored") and the room's held
    // messages go again
    function sendAnyway() {
        var devices = refusedDevices, room = roomId, core = rustrx
        if (!devices.length) return
        //: remorse on a message not sent: it goes to the unverified devices now, by the user's choice
        //% "Sending to unverified devices"
        msg.remorseAction(qsTrId("rustrx-re-send-anyway"), function () {
            core.command({ cmd: "send_anyway", room_id: room, devices: devices })
        })
    }
    // Block on the failed message (the author, 12-08): each device as the
    // person page's Block this device, after the row's remorse; the message
    // then goes with Send again
    function blockDevices() {
        var devices = blockable, room = roomId, core = rustrx
        if (!devices.length) return
        //: remorse on a message not sent: the devices it names get no keys to your messages from now on
        //% "Blocking %n devices"
        msg.remorseAction(qsTrId("rustrx-re-block-devices", devices.length), function () {
            for (var i = 0; i < devices.length; i++)
                core.command({ cmd: "set_device_blocked", user_id: devices[i].user_id, device_id: devices[i].device_id,
                               blocked: true, room_id: room })
        })
    }
    // a picture or file on its way: the share of it the server has (0..1)
    readonly property bool uploading: model.send_state === "sending" && model.upload_total > 0
    readonly property real uploadFraction: uploading ? Math.min(1, model.upload_done / model.upload_total) : 0
    // a picture or file still going out (queued or uploading) can be
    // stopped: the SDK aborts a running upload and drops the message
    readonly property bool cancellable: (isMedia || isFile) && model.send_state === "sending" && !!model.txn_id
    function cancelUpload() {
        rustrx.command({ cmd: "redact", room_id: roomId, txn_id: model.txn_id })
    }
    // captured here for the same reason as reactionList
    readonly property var pollAnswers: model.answers ? model.answers : []
    readonly property bool pollEnded: model.ended === true
    // an undisclosed poll keeps its votes until it ends: no counts and no
    // bars before, one's own mark only (0.8.6, the author's wish)
    readonly property bool pollCountsShown: model.disclosed !== false || pollEnded
    readonly property int pollTotal: {
        var t = 0
        for (var i = 0; i < pollAnswers.length; i++) t += pollAnswers[i].count
        return t
    }
    // a tap on an answer: with one answer allowed it is the vote; with
    // several a tap adds that answer or takes it away again (the vote is
    // the whole choice each time), no more than the poll allows
    // (the choice sent last counts until the row brings the vote back: a
    // second tap before the sync would build on the old one and drop the first)
    property var pollSent: null
    onPollAnswersChanged: pollSent = null
    function pollVote(id) {
        if (readOnly) return
        var max = model.max_selections > 1 ? model.max_selections : 1
        var picked = [id]
        if (max > 1) {
            var had = false, i, before = []
            if (pollSent !== null) before = pollSent.slice()
            else for (i = 0; i < pollAnswers.length; i++) if (pollAnswers[i].mine) before.push(pollAnswers[i].id)
            picked = []
            for (i = 0; i < before.length; i++) {
                if (before[i] === id) had = true
                else picked.push(before[i])
            }
            if (!had) {
                if (picked.length >= max) return
                picked.push(id)
            }
        }
        pollSent = picked
        rustrx.command({ cmd: "poll_vote", room_id: roomId, event_id: msg.eventId, answers: picked })
    }
    readonly property bool canAct: isEvent && msgType !== "membership" && msgType !== "state" && msgType !== "redacted"
    // a reaction goes on state rows too: a wave on a join (Matrix allows one
    // on any event; the core counts them, the SDK does not)
    readonly property bool canReact: canAct || ((msgType === "membership" || msgType === "state") && eventId.length > 0)
    // the reactions offered in the menu; the first stays where it always was

    property bool exporting
    // a tap opens the copy in another app; "Save" only saves it
    property bool exportOpens
    // a file opening or saving, a sound being fetched: a spinner in the
    // time line, and taps wait for it (0.8 audit, item 7)
    readonly property bool busy: exporting || wantPlay

    // a message from a device its sender has not verified (the core's red shield)
    readonly property bool unverified: !!model.shield && model.shield.indexOf("red") === 0

    // GIFs move (AnimatedImage; Image shows the first frame only). In the
    // chat only those in view play, by themselves if "Play GIFs" is on,
    // else after a tap; once, unless "Loop GIFs" is on. The thumbnail may be
    // a still JPEG, so the moving one is the full file (the author, 0.8).
    // A sticker has no type from the core and its file is always the full
    // one, named by its bytes (.gif for a GIF, timeline.rs get_media): a
    // GIF sticker moves as a GIF picture does (dodoradio, 12-03)
    readonly property bool isGif: msgType === "image" ? model.mime === "image/gif"
                                  : msgType === "sticker" && /\.gif$/i.test(model.media_path || "")
    readonly property bool inView: {
        // first: other rows take no dependency on the scroll (audit T12)
        if (!isGif) return false
        var v = msg.ListView.view
        if (!v || !msg.visible || !Qt.application.active) return false
        return msg.y + msg.height > v.contentY && msg.y < v.contentY + v.height
    }
    // played by a tap, until it leaves the view
    property bool gifTapped
    // played to its end once (no looping): it stays on its last frame
    property bool gifDone
    // it moves right now (set from inside the picture's component)
    property bool gifAnimating
    // its frames once the full file is read (0 before): a GIF of one frame
    // is a still picture, its tap opens the viewer and it has no mark
    property int gifFrames
    readonly property bool gifWanted: isGif && inView && !gifDone && (gifTapped || app.settings.gifAutoplay)
    onInViewChanged: if (!inView) { gifTapped = false; gifDone = false }
    // while the chat moves GIFs hold their frame (paused: playing false
    // would start them over) and one that comes into view meanwhile starts
    // once the chat stops (Qt 5.6 drops paused when a GIF starts)
    readonly property bool listMoving: isGif && !!msg.ListView.view && msg.ListView.view.moving
    property bool gifRun
    function updateGifRun() { gifRun = gifWanted && (gifRun || !listMoving) }
    onListMovingChanged: updateGifRun()
    // the moving GIF needs the full file: fetched when it is to play
    onGifWantedChanged: { updateGifRun(); fetchGif() }
    property bool gifAsked
    function fetchGif() {
        if (gifAsked || !gifWanted || !mediaRowNow() || !eventId.length || model.media_path && model.media_path.length || held || largeWaits) return
        gifAsked = true
        rustrx.getMedia(roomId, eventId, false)
    }

    // other apps cannot read this app's data folder: a copy goes to the
    // folder for its kind (Pictures, Videos, Music, Documents, Downloads)
    // (a file still on its way has no event to fetch it by: nothing yet;
    // its id was asked for and "leading sigil is incorrect" came back)
    function openMedia() {
        if (!eventId.length) return
        exporting = true
        exportOpens = true
        rustrx.exportMedia(roomId, model.event_id)
    }
    function saveMedia() {
        if (!eventId.length) return
        exporting = true
        exportOpens = false
        rustrx.exportMedia(roomId, model.event_id)
    }

    // audio plays in place once the file is in the cache; an audio row gets
    // its player at the first tap, not as it scrolls in (audit MI5)
    property bool wantPlay
    property bool audioUsed
    // a tap on the seek bar before the sound was loaded: where it starts (ms), -1 none
    property real pendingSeek: -1
    // the seek bar's tap or drag: there, playing (a stopped sound starts there)
    function seekAudio(ms) {
        if (!eventId.length || !canAct) return
        if (player && player.source.toString().length) {
            player.seek(ms)
            if (!playing) player.play()
            return
        }
        pendingSeek = ms
        audioUsed = true
        loadAudio()
    }
    // a sound fetched to play once it is in the cache (the tap, the seek bar)
    function loadAudio() {
        wantPlay = true
        rustrx.getMedia(roomId, eventId, false)
        // a sound waits for a tap where pictures do: saved now
        if (!mediaAutoload) autoSaveLoaded()
    }
    readonly property bool voice: msgType === "audio" && model.voice === true
    // what the composer's "Replying to: %1" names: a voice message by its
    // kind, not its file name (0.9.4, V2); the export keeps the body
    readonly property string replyBody: voice ? qsTrId("rustrx-la-voice-message") : (model.body || "")
    // the next speed of the toggle (Voice.rates), then the first again
    function nextVoiceRate() { app.settings.voiceRate = Voice.nextRate(app.voiceRate) }
    readonly property var player: audioLoader.item
    readonly property bool playing: player !== null && player.playbackState === Audio.PlayingState
    Loader {
        id: audioLoader
        active: msgType === "audio" && audioUsed
        sourceComponent: Audio {
            source: model.media_path && model.media_path.length ? "file://" + model.media_path : ""
            onSourceChanged: if (msg.wantPlay && source.toString().length) { msg.wantPlay = false; play() }
            onSeekableChanged: if (seekable && msg.pendingSeek >= 0) { seek(msg.pendingSeek); msg.pendingSeek = -1 }
            // a voice message at the chosen speed (Qt's player keeps the
            // pitch, GStreamer's scaletempo)
            playbackRate: msg.voice ? app.voiceRate : 1
        }
    }

    // A double tap replies, without the long press (side swipes belong to
    // the tabs and the room page), on every message, pictures and files
    // included: a single tap waits the double-tap interval before it opens
    // anything, as Qt cannot know at the first release whether a second tap
    // follows (the author: a double tap on a picture must reply). Only a
    // failed message acts at once: a tap sends it again.
    readonly property bool tapsAtOnce: failed
    onDoubleClicked: {
        singleTap.stop()
        if (tapsAtOnce || !canAct) return
        // "Double tap reacts" (Settings > App): ❤️ on, or off again
        if (app.settings.doubleTapReact) {
            if (eventId.length && !readOnly) rustrx.command({ cmd: "react", room_id: roomId, event_id: eventId, key: "❤️" })
            return
        }
        msg.reply(model.event_id, (model.sender_name || model.sender) + ": " + replyBody)
    }
    onClicked: {
        tapOnContent = Details.inside(tapRect(), mouse.x, mouse.y)
        tapX = mouse.x
        tapY = mouse.y
        if (!tapsAtOnce) { singleTap.restart(); return }
        // the second tap of a double tap, or a tap while it still loads
        if (tapCalm.running || busy) return
        tapCalm.restart()
        msg.tapped()
    }
    Timer {
        id: singleTap
        interval: Qt.styleHints.mouseDoubleClickInterval
        onTriggered: msg.tapped()
    }
    Timer { id: tapCalm; interval: Qt.styleHints.mouseDoubleClickInterval }

    // A picture's, video's, sticker's or file's own tap (open, play, load)
    // is a tap on it (tapTarget: the picture, the file's line) only; a tap
    // elsewhere on the row, its time line below, does what it does on a
    // text message: the details, or a thread reply's thread (the author,
    // 12-03). Taken where the tap landed, as the single tap acts later.
    property Item tapTarget: null
    property bool tapOnContent
    // where it landed (the row's coordinates): a gallery's cell
    property real tapX
    property real tapY
    function tapRect() {
        if (!tapTarget || !tapTarget.visible) return null
        var p = tapTarget.mapToItem(msg, 0, 0)
        return { x: p.x, y: p.y, w: tapTarget.width, h: tapTarget.height }
    }

    function tapped() {
        // a run of removed messages' line: shown one by one (openRun)
        if (removedLine) {
            var v = msg.ListView.view
            if (v && v.model && v.model.openRun) v.model.openRun(index)
            return
        }
        // not sent: a tap sends it again as it was (0.8 audit, item 6)
        if (failed) {
            if (model.txn_id && !tooLarge) msg.resend(model.txn_id)
            return
        }
        if (Details.splitsTaps(msgType) && !tapOnContent) {
            if (model.thread_root && !inThread) msg.openThread(model.thread_root, false)
            else msg.turnDetails()
            return
        }
        // a reply in a thread, shown in the room's flow: on to its thread
        // (pictures, files, sounds and places still open themselves)
        if (model.thread_root && !inThread && !isMedia && !isGallery && !isFile && msgType !== "audio" && msgType !== "location") {
            msg.openThread(model.thread_root, false)
            return
        }
        // a covered spoiler: the first tap on it uncovers, nothing opens
        if (spoilerCovered && tapOnContent) {
            spoilerOpened = true
            if (eventId.length) app.spoilerMediaOpen[eventId] = true
            return
        }
        // a picture, file or sound still on its way has nothing to open yet
        if (!eventId.length && (isMedia || isGallery || isFile || msgType === "audio")) return
        if (msgType === "audio") {
            audioUsed = true
            if (!player) return
            if (playing) { player.pause(); return }
            if (player.source.toString().length) { player.play(); return }
            loadAudio()
        } else if (msgType === "location" && model.geo_uri) {
            if (/^geo:/i.test(model.geo_uri)) app.openExternal(model.geo_uri)   // a maps app (Pure Maps) takes geo:
        } else if (held) {
            // not loaded by the setting: the tap loads it here
            loadHeld()
        } else if (isGallery) {
            openGalleryItem()
        } else if (msgType === "video") {
            pageStack.push(Qt.resolvedUrl("../pages/VideoPage.qml"), { roomId: roomId, eventId: eventId,
                           source: model.media_path || "" })
        } else if (largeWaits && !(model.thumb_path && model.thumb_path.length)) {
            // nothing to show yet: the tap loads it here
            loadLarge()
        } else if (isGif && !gifAnimating && gifFrames !== 1) {
            // a GIF standing still plays at a tap; a tap on a moving one opens it
            gifDone = false
            gifTapped = true
            largeAsked = true
            fetchGif()
        } else if (msgType === "image" || msgType === "sticker") {
            // (a full file that is no picture drawn here leaves the thumbnail, UC2)
            var full = model.media_path && model.media_path.length && rustrx.isPicture(model.media_path) ? model.media_path : ""
            // a swipe there goes through this list's other pictures
            pageStack.push(Qt.resolvedUrl("../pages/ImagePage.qml"), { roomId: roomId, eventId: eventId, mime: isGif ? "image/gif" : model.mime || "",
                           source: full || model.thumb_path || "", fullLoaded: !!(model.media_path && model.media_path.length),
                           // the chat opens only this picture: a back swipe is the
                           // way back to the chat (the author, 12-03); swiping
                           // through pictures is Media and files' (rows there)
                           rows: null })
        } else if (isMedia || isFile) {
            openMedia()
        } else if (!plainLine) {
            // the rest has no tap of its own: its details
            msg.turnDetails()
        }
    }

    // a gallery's cell under the tap: a picture in the viewer, which swipes
    // through the gallery's pictures; a video in the player
    function openGalleryItem() {
        // the grid is the tap's target (galleryBox is out of this scope)
        var g = isGallery ? msg.tapTarget : null
        if (!g || typeof g.cellAt !== "function") return
        var p = g.mapFromItem(msg, tapX, tapY)
        var i = g.cellAt(p.x, p.y)
        if (i < 0) { msg.turnDetails(); return }
        var it = model.items[i] || {}
        var key = g.key(i)
        var from = inThread ? rustrx.thread : rustrx.timeline
        if (it.type === "video") {
            pageStack.push(Qt.resolvedUrl("../pages/VideoPage.qml"), { roomId: roomId, eventId: eventId, index: i,
                           source: from.mediaPath(key) })
            return
        }
        var full = from.mediaPath(key)
        if (!(full.length && rustrx.isPicture(full))) full = ""
        pageStack.push(Qt.resolvedUrl("../pages/ImagePage.qml"), { roomId: roomId, eventId: eventId, mime: it.mime || "",
                       source: full || g.shown(i), fullLoaded: full.length > 0,
                       galleryItems: model.items, galleryIndex: i, itemsFrom: from, rows: null })
    }

    // a received file, saved: opened there (app.openSavedFile)
    function openFile(path) { app.openSavedFile(path) }

    // only while this row waits for something (audit T5)
    Connections {
        target: exporting || wantPlay || gifAsked ? rustrx : null
        onMediaExported: {
            if (!exporting || eventId !== model.event_id) return
            exporting = false
            if (exportOpens) msg.openFile(path)
            else Notices.show(qsTrId("rustrx-no-saved").arg(path))
        }
        // the error names no event: whatever waited for a file stops waiting
        onErrorOccurred: {
            if (cmd === "get_media") { exporting = false; wantPlay = false; gifAsked = false }
            else if (cmd === "place_saved") exporting = false
        }
    }

    // a media row asks for its picture once it is on screen: the thumbnail
    // where there is one, else the image itself. An upload still on its way
    // has no event yet; it asks once the server has given it one.
    // the row's type as the model has it now: a reused row that takes
    // another event runs onEventIdChanged before msgType follows, and a
    // call row asked for a picture ("Loading the picture did not work",
    // when a call's chat opened, 12-05)
    function mediaRowNow() {
        var t = model.type
        return t === "image" || t === "video" || t === "sticker"
    }
    function requestPicture() {
        if (!isMedia || !mediaRowNow() || !eventId.length) return
        if (model.thumb_path && model.thumb_path.length || model.media_path && model.media_path.length) return
        if (held) return
        if (model.has_thumb) rustrx.getMedia(roomId, eventId, true)
        else if (msgType !== "video" && !largeWaits) rustrx.getMedia(roomId, eventId, false)
    }
    // a file larger than Tunables.mediaAutoLoadMaxBytes by its event is
    // fetched whole only at a tap (audit FFI-3); a thumbnail still comes
    readonly property bool largeFile: isMedia && msgType !== "video" && !!model.size && model.size > Tunables.mediaAutoLoadMaxBytes
    property bool largeAsked
    readonly property bool largeWaits: largeFile && !largeAsked && !(model.media_path && model.media_path.length)
    // both loads come from a tap only: on a GIF that tap also plays it,
    // with "Play GIFs" off too (no second tap after the load)
    function loadLarge() {
        largeAsked = true
        if (isGif) { gifDone = false; gifTapped = true }
        rustrx.getMedia(roomId, eventId, false)
        fetchGif()
    }
    // "Load pictures and videos automatically" (Settings > App) says no
    // for this room: nothing is fetched, the thumbnail included, until a
    // tap (the page sets mediaAutoload, app.mediaLoadsIn); one's own are
    // always shown
    property bool mediaAutoload: true
    // how a picture without a bubble gets its rounded corners: "layer" (a
    // layer and RoundMask), "off" (square, for measuring the layer's cost;
    // the room page's dconf debugPictureRounding)
    property string pictureRounding: "layer"
    property bool heldAsked
    readonly property bool held: (isMedia && !own && !mediaAutoload && !heldAsked
                                  && !(model.thumb_path && model.thumb_path.length) && !(model.media_path && model.media_path.length))
                                 || (isGallery && !own && !mediaAutoload && !heldAsked)
    // a picture or video sent as a spoiler, not yet tapped open (for the
    // rest of this run: app.spoilerMediaOpen)
    readonly property bool spoilerCovered: model.spoiler === true && (msgType === "image" || msgType === "video" || isGallery)
                                           && !spoilerOpened && !app.spoilerMediaOpen[eventId]
    property bool spoilerOpened
    function loadHeld() {
        heldAsked = true
        if (isGif) { gifDone = false; gifTapped = true }
        fetchGif()
        autoSaveLoaded()
    }
    // "Save received media" (Settings > App, or the room's own choice)
    // saves a file held back by the autoload setting once it is loaded;
    // the core decides whether it is one to save (auto_save.rs)
    function autoSaveLoaded() {
        if (!own && eventId.length) rustrx.command({ cmd: "auto_save_loaded", room_id: roomId, event_id: eventId })
    }
    // a tap, or the setting or the room now allowing it: fetched as any row
    onHeldChanged: if (!held) requestPicture()
    Component.onCompleted: {
        requestPicture()
        updateGifRun()
        fetchGif()
        syncSpoilers()
        updateLinkCard()
    }
    onEventIdChanged: { requestPicture(); fetchGif() }

    // a card for the first web link of a text (LinkPreview.firstLink), where
    // "Link previews" (Settings > Privacy) allows it in this room: the page
    // sets linkPreviews (app.linkPreviewsIn). The server fetches the link;
    // the bridge asks once per link and keeps the answer (Rustrx::linkPreview)
    property bool linkPreviews
    readonly property string previewUrl: linkPreviews && eventId.length > 0 && !tooLongToShow
                                         && (msgType === "text" || msgType === "notice" || msgType === "emote")
                                         ? LinkPreview.firstLink(htmlText.length ? htmlText : (model.body_html || "")) : ""
    // { title, site, image_path }, empty until the answer is in
    property var linkCard: ({})
    readonly property bool linkCardIn: linkCard.site !== undefined
    readonly property bool linkCardShown: previewUrl.length > 0 && !!(linkCard.title || linkCard.image_path)
    function updateLinkCard() { linkCard = previewUrl.length ? rustrx.linkPreview(roomId, previewUrl) : ({}) }
    onPreviewUrlChanged: updateLinkCard()
    Connections {
        target: msg.previewUrl.length && !msg.linkCardIn ? rustrx : null
        onLinkPreviewArrived: if (url === msg.previewUrl) msg.updateLinkCard()
    }

    // the size of Twemoji in the small lines is set by the page (RoomPage,
    // ThreadPage) on its model

    // the choice (SelectPage only): over the whole row, above everything in
    // it, and Silica's check in a circle (as in the room list's filter
    // menu), lit while chosen, in the room every bubble leaves beside it
    Loader {
        anchors.fill: parent
        z: 10
        active: msg.selecting
        sourceComponent: Item {
            readonly property bool can: msg.selectable()
            MouseArea {
                anchors.fill: parent
                onClicked: if (parent.can) msg.toggleSelected()
            }
            Image {
                visible: parent.can
                x: own ? Theme.horizontalPageMargin : parent.width - Theme.horizontalPageMargin - width
                anchors.verticalCenter: parent.verticalCenter
                source: "image://theme/icon-m-acknowledge?" + (msg.selected ? Theme.highlightColor : Theme.secondaryColor)
                sourceSize.width: Theme.iconSizeSmall
                sourceSize.height: Theme.iconSizeSmall
                opacity: msg.selected ? 1.0 : Theme.opacityLow
            }
        }
    }

    Loader {
        id: loader
        width: parent.width
        sourceComponent: model.kind === "date" ? dateDivider
                       : model.kind === "readmarker" ? readMarker
                       : runHidden ? empty
                       : removedLine ? removedRunRow
                       : model.kind === "event" ? (plainLine ? plainRow : eventRow) : empty
    }

    // "N hours later", centred as the day's divider and in its look
    Component {
        id: gapLine
        Label {
            width: loader.width
            topPadding: Theme.paddingMedium
            bottomPadding: Theme.paddingMedium
            horizontalAlignment: Text.AlignHCenter
            color: Theme.secondaryHighlightColor
            font.pixelSize: Theme.fontSizeExtraSmall
            //: a line between two messages more than an hour apart on the same day: %n whole hours
            //% "%n hours later"
            text: qsTrId("rustrx-la-hours-later", gapHours)
        }
    }

    // a run of removed messages as one quiet line, as state changes are;
    // a tap shows them one by one (the author, 12-07)
    Component {
        id: removedRunRow
        Column {
            width: loader.width
            Loader { active: gapHours > 0; visible: active; sourceComponent: gapLine }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeExtraSmall
                font.italic: true
                color: Theme.secondaryColor
                //: several removed messages one after another, shown as one line: %n of them
                //% "%n messages removed"
                text: qsTrId("rustrx-la-removed-run", removedRun ? removedRun.count : 0)
            }
        }
    }

    Component { id: empty; Item { height: 0 } }

    Component {
        id: dateDivider
        Item {
            height: Theme.itemSizeExtraSmall
            Label {
                anchors.centerIn: parent
                text: app.dayLabel(model.ts)
                color: Theme.secondaryHighlightColor
                font.pixelSize: Theme.fontSizeExtraSmall
            }
        }
    }

    Component {
        id: readMarker
        Item {
            height: Theme.paddingLarge
            Separator {
                anchors.verticalCenter: parent.verticalCenter
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                color: Theme.highlightColor
                horizontalAlignment: Qt.AlignHCenter
            }
        }
    }

    // state changes and membership as one quiet line, without a bubble:
    // a component of its own, so these rows build no bubble (audit T5)
    // the rows' width from the loader by its id, not from parent: the
    // loader lets go of its item (parent null) before deleting it, when
    // the row's kind changes, and a binding on parent.width then threw
    Component {
        id: plainRow
        Column {
            width: loader.width
            readonly property real sideMargin: Theme.horizontalPageMargin
            Loader { active: gapHours > 0; visible: active; sourceComponent: gapLine }

            Label {
                x: sideMargin
                width: parent.width - 2 * sideMargin
                text: model.body || ""
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeExtraSmall
                color: Theme.secondaryColor
            }
            // its reactions, close under the line (a wave on a join, as nheko has it)
            Loader {
                readonly property real maxWidth: parent.width - 2 * sideMargin
                readonly property real gap: Theme.paddingSmall
                x: sideMargin
                active: reactionList.length > 0
                visible: active
                sourceComponent: reactionPills
            }
        }
    }

    Component {
        id: eventRow
        Column {
            width: loader.width
            Loader { active: gapHours > 0; visible: active; sourceComponent: gapLine }

            readonly property real sideMargin: Theme.horizontalPageMargin
            // a group's picture beside another's bubble, at its outer side;
            // every bubble of the run keeps its place, so they line up. One's
            // own has none (the author, 12-03): own messages end at the
            // page's margin
            readonly property real avatarSize: Theme.iconSizeSmall
            readonly property real avatarGap: Theme.paddingSmall
            readonly property real avatarSlot: senderCues && !own ? avatarSize + avatarGap : 0
            // the gap a bubble keeps on the far side, the same for both:
            // own messages start no further left than itemSizeSmall from the
            // left edge, others' end no further right than itemSizeSmall
            // from the right edge, so the two sides never meet (the author,
            // 12-03: one's own always stand out on the right)
            readonly property real farGap: Theme.itemSizeSmall
            readonly property real bubbleWidth: width - sideMargin - farGap - avatarSlot
            readonly property real pad: Math.round(Theme.paddingMedium * app.chatScale)
            // the widest the content of a bubble gets
            readonly property real innerMax: bubbleWidth - 2 * pad

            // the bubble: own messages at the right in the highlight colour,
            // others at the left with the sender's name on top (in a group
            // its picture beside the run's first, senderAvatar).
            // A picture or video sent on its own (no caption, no reply) has
            // no bubble: the picture itself, its corners rounded as one,
            // the name above and the time below it.
            Item {
                id: bubble
                readonly property bool bare: isMedia && msgType !== "sticker" && replyTo === null
                                             && !(model.caption && model.caption.length)
                // the corners (the author, 12-22): a tenth rounder than the
                // half of paddingLarge they were (20 px at the Jolla Phone's
                // 1.5), and one corner far less round (70 % less, 5 px)
                // where the bubble comes from: one's own from the bottom
                // right, others' from their name at the top left. A
                // picture without a bubble has all four round.
                readonly property real round: Math.round(Theme.paddingLarge / 2 * 1.1)
                readonly property real sharp: Math.round(Theme.paddingLarge / 2 * 0.3)
                readonly property string sharpCorner: own ? "bottomRight" : "topLeft"
                readonly property real edge: bare ? 0 : pad
                x: own ? parent.width - width - sideMargin : sideMargin + parent.avatarSlot
                width: inner.width + 2 * edge
                height: inner.height + 2 * edge

                // the chat jumped here from a reply's quote: a moment of
                // highlight, made only then and kept until it has faded
                Loader {
                    anchors.fill: parent
                    active: msg.flash || msg.flashFading
                    sourceComponent: Component {
                        BubbleShape {
                            radius: bubble.round
                            sharpRadius: bubble.sharp
                            sharpCorner: bubble.bare ? "" : bubble.sharpCorner
                            color: Theme.rgba(Theme.highlightBackgroundColor, Theme.opacityHigh)
                            opacity: 0
                            Behavior on opacity { FadeAnimation { duration: Tunables.jumpFlashMs } }
                            Component.onCompleted: {
                                msg.flashFading = true
                                opacity = Qt.binding(function () { return msg.flash ? 1 : 0 })
                            }
                            onOpacityChanged: if (opacity === 0 && !msg.flash) msg.flashFading = false
                        }
                    }
                }
                BubbleShape {
                    visible: !bubble.bare
                    anchors.fill: parent
                    radius: bubble.round
                    sharpRadius: bubble.sharp
                    sharpCorner: bubble.sharpCorner
                    color: own ? Theme.rgba(Theme.highlightBackgroundColor, Theme.opacityFaint)
                               : Theme.rgba(Theme.primaryColor, Theme.opacityFaint / 2)
                }

                // the sender's picture at the bubble's outer side, its centre
                // level with the name line's (the author, 12-03): the name's
                // line box (senderName), never above the bubble's top; the
                // run's first message only, never one's own
                Loader {
                    id: senderAvatar
                    readonly property real size: bubble.parent.avatarSize
                    active: senderCues && runFirst && !own
                    visible: active
                    x: -bubble.parent.avatarGap - size
                    y: Math.max(0, Math.round(bubble.edge + (senderName.implicitHeight - size) / 2))
                    width: size
                    height: size
                    sourceComponent: senderPicture
                }

                // who has read up to here as pictures beside the bubble's
                // bottom corner, in the free space (Read by markers, Element's):
                // the newest first, never oneself; as many as fit, five at
                // most, the rest "+N". No taps of their own: the row's
                Loader {
                    id: readMarkers
                    readonly property var people: ReadMarkers.showsAvatars(app.showReadBy, app.settings.readMarkers)
                                                  ? ReadMarkers.people(model.read_markers, app.ownReader) : []
                    readonly property real gap: Theme.paddingSmall
                    // up to the screen's edge but a small padding
                    readonly property real room: (own ? bubble.x : msg.width - bubble.x - bubble.width) - 2 * gap
                    active: people.length > 0
                    visible: active
                    anchors.bottom: parent.bottom
                    x: own ? -width - gap : parent.width + gap
                    sourceComponent: readMarkerRow
                }

                Column {
                    id: inner
                    x: bubble.edge
                    y: bubble.edge
                    spacing: padSmall / 2
                    // the widest the time line and the details get: on a
                    // picture, video, sticker or file the width of what it
                    // shows (with its caption or quote), so a long "read by"
                    // never widens the message and moves the picture off its
                    // side (the author, 12-03); on the rest the bubble's
                    readonly property real lineMax: Details.lineMax(msgType, innerMax,
                        [mediaBox.active ? mediaBox.width : 0, galleryBox.active ? galleryBox.width : 0, msgType === "file" ? bodyRow.width : 0,
                         captionBox.active ? captionBox.width : 0, quoteBox.active ? quoteBox.width : 0])
                    Binding { target: msg; property: "tapTarget"; value: isMedia ? mediaBox.item : isGallery ? galleryBox.item : msgType === "file" ? bodyRow : null }

                    Label {
                        id: senderName
                        // none in a direct chat; in a group on a run's first only
                        visible: !own && chatKind !== "direct" && runFirst
                        width: Math.min(implicitWidth, innerMax)
                        // a name another member has too: the user ID after it (audit UC7)
                        // a role (owner, admin, moderator): its word after the
                        // name, as the member list has it (room_settings' staff)
                        readonly property string roleWord: !own && chatKind !== "direct" && runFirst ? app.roleText(app.senderRole(roomId, model.sender || "")) : ""
                        textFormat: model.sender_ambiguous || roleWord.length ? Text.StyledText : Text.PlainText
                        text: (model.sender_ambiguous
                              ? Markup.escaped(model.sender_name || "") + " <font color=\"" + Theme.secondaryColor + "\">"
                                + Markup.escaped(model.sender || "") + "</font>"
                              : roleWord.length ? Markup.escaped(model.sender_name || model.sender || "")
                              : model.sender_name || model.sender || "")
                              + (roleWord.length ? " <font color=\"" + Theme.secondaryHighlightColor + "\">" + Markup.escaped(roleWord) + "</font>" : "")
                        truncationMode: TruncationMode.Fade
                        // a group's: bold (the shipped Semibold: the system
                        // font has no bold) in the person's colour, a size up
                        font.pixelSize: senderCues ? fontSmall : fontExtraSmall
                        font.family: senderCues ? app.semiboldFontFamily : Theme.fontFamily
                        color: nameTap.pressed ? Theme.highlightColor : personColour || Theme.secondaryHighlightColor
                        // a tap mentions the sender in the text field (as
                        // Fractal); a long press opens the menu as anywhere
                        // on the row; a double tap mentions once
                        MouseArea {
                            id: nameTap
                            anchors.fill: parent
                            enabled: !msg.selecting
                            onClicked: msg.mentionSender(model.sender || "", model.sender_name || model.sender || "")
                            // connected, so the second tap of a double tap is no click
                            onDoubleClicked: { }
                            onPressAndHold: if (msg.menu) msg.openMenu()
                        }
                    }

                    // the message this one replies to: who said it and its first lines
                    // in a bubble of its own, a shade darker than the message's,
                    // the line its left edge
                    Loader {
                        id: quoteBox
                        active: replyTo !== null
                        visible: active
                        sourceComponent: Component {
                            Item {
                                width: Math.min(quote.implicitWidth + Tunables.barWidth + 2 * padSmall, innerMax)
                                height: quote.height + 2 * padSmall
                                MouseArea {
                                    anchors.fill: parent
                                    enabled: !!(replyTo && replyTo.event_id)
                                    onClicked: msg.jumpTo(replyTo.event_id)
                                }

                                Rectangle {
                                    anchors.fill: parent
                                    radius: Theme.paddingSmall
                                    color: Qt.rgba(0, 0, 0, Tunables.quoteShade)
                                }
                                Rectangle {
                                    width: Tunables.barWidth
                                    height: parent.height
                                    color: Theme.secondaryHighlightColor
                                }

                                Label {
                                    id: quote
                                    x: Tunables.barWidth + padSmall
                                    y: padSmall
                                    width: parent.width - Tunables.barWidth - 2 * padSmall
                                    wrapMode: Text.Wrap
                                    maximumLineCount: Tunables.quoteLines
                                    elide: Text.ElideRight
                                    font.pixelSize: fontExtraSmall
                                    color: Theme.secondaryColor
                                    textFormat: Text.StyledText
                                    text: {
                                        var r = replyTo
                                        if (!r) return ""
                                        var quoted
                                        // a leading paragraph or break would leave an empty line under the name
                                        if (r.html === "<rustrx-too-long>") quoted = "<i>" + qsTrId("rustrx-la-too-long") + "</i>"
                                        // a voice message by its kind, not its file name (F44)
                                        else if (r.voice) quoted = qsTrId("rustrx-la-voice-message")
                                        else if (r.html && r.html.length) quoted = SenderColours.colourMentions(r.html.replace(/^(\s|<p[^>]*>|<br\s*\/?>)+/i, ""), app.senderColours)
                                        else if (r.body !== undefined) quoted = rustrx.emojify(Markup.escaped(r.body).replace(/\n/g, "<br>"),
                                                                                               Math.round(fontExtraSmall * Tunables.emojiScale))
                                        //: the quoted message of a reply while it is fetched
                                        //% "Loading the original message"
                                        else if (r.pending) quoted = "<i>" + qsTrId("rustrx-la-reply-loading") + "</i>"
                                        //: the quoted message of a reply cannot be had (deleted, or no access)
                                        //% "Original message not available"
                                        else quoted = "<i>" + qsTrId("rustrx-la-reply-missing") + "</i>"
                                        var who = Markup.escaped(r.sender_name || r.sender)
                                        var id = r.sender_ambiguous && r.sender ? " <font color=\"" + Theme.secondaryColor + "\">"
                                                                                  + Markup.escaped(r.sender) + "</font>" : ""
                                        // the quoted person in their colour, oneself too
                                        var whoColour = app.personColour(r.sender || "") || Theme.secondaryHighlightColor
                                        return (who.length ? "<font color=\"" + whoColour + "\">" + who + "</font>" + id + "<br>" : "") + quoted
                                    }
                                }
                            }
                        }
                    }

                    // a thin bar marks a mention; plain bodies get their addresses linked
                    Row {
                        id: bodyRow
                        // what goes beside the text: the mention bar, a file's or a
                        // place's icon, a voice message's speed
                        readonly property real lead: (mentionBar ? spacing + Tunables.barWidth : 0)
                                                     + (markIcon.visible ? spacing + markIcon.width : 0)
                                                     + (kindIcon.active ? spacing + kindIcon.width : 0)
                                                     + (speedToggle.active ? spacing + speedToggle.width : 0)
                        visible: !isMedia && !isGallery
                        // as wide as its parts: the text's own width on the
                        // text (a Row's width from it made a binding loop at
                        // each text size change, 0.8.9)
                        spacing: Theme.paddingSmall
                        Rectangle { visible: mentionBar; width: Tunables.barWidth; height: codeShown ? codeText.height : body.height; color: Theme.highlightColor }
                        // what no message can pass for: a lock on one that
                        // cannot be read yet, a struck circle on a removed
                        // one, a warning on the homeserver's own notice
                        Icon {
                            id: markIcon
                            readonly property string mark: msgType === "utd" ? "image://theme/icon-s-secure"
                                                           : msgType === "redacted" ? "image://theme/icon-s-blocked"
                                                           : model.server_notice === true ? "image://theme/icon-s-filled-warning" : ""
                            visible: mark.length > 0
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.round(fontMedium * Tunables.emojiScale)
                            height: width
                            sourceSize.width: width
                            sourceSize.height: height
                            source: mark
                            color: model.server_notice === true ? mainColor : dimColor
                        }
                        // the kind of file at a glance (the system's icon for
                        // its type), a pin on a place (0.8 audit, icons)
                        Loader {
                            id: kindIcon
                            active: msgType === "file" || msgType === "location"
                            visible: active
                            anchors.verticalCenter: parent.verticalCenter
                            width: Theme.iconSizeMedium
                            height: width
                            // the file icons keep their own colours, as in the file manager
                            sourceComponent: msgType === "file" ? fileIcon : model.live_until ? livePin : placeIcon
                            Component {
                                id: fileIcon
                                HighlightImage {
                                    sourceSize.width: width
                                    sourceSize.height: height
                                    source: Theme.iconForMimeType(model.mime || "")
                                    highlighted: msg.highlighted
                                }
                            }
                            // a live location: the filled pin (as the inbox and the room's
                            // banner have it); a place: the theme's outlined one
                            Component {
                                id: livePin
                                LivePin {
                                    size: Theme.iconSizeMedium
                                    color: mainColor
                                }
                            }
                            Component {
                                id: placeIcon
                                Icon {
                                    sourceSize.width: width
                                    sourceSize.height: height
                                    source: "image://theme/icon-m-location"
                                    color: mainColor
                                }
                            }
                        }
                        Label {
                            id: body
                            visible: !codeShown
                            width: Math.min(implicitWidth, innerMax - bodyRow.lead)
                            font.pixelSize: fontMedium
                            wrapMode: Text.Wrap
                            // a long text folded (FluffyChat's): its first lines
                            readonly property bool foldable: msgType === "text" || msgType === "notice" || msgType === "emote"
                            maximumLineCount: foldable && !unfolded ? Tunables.foldLines : 1000000
                            elide: foldable && !unfolded ? Text.ElideRight : Text.ElideNone
                            textFormat: codeInline ? Text.RichText
                                        : msgType === "text" || msgType === "notice" || msgType === "emote" || htmlText.length > 0 ? Text.StyledText : Text.PlainText
                            color: msgType === "utd" || msgType === "redacted" || msgType === "unknown" || tooLongToShow ? dimColor : mainColor
                            font.italic: msgType === "emote" || msgType === "utd" || msgType === "redacted" || msgType === "unknown" || tooLongToShow
                            linkColor: Theme.secondaryHighlightColor
                            // its links' taps (no onLinkActivated: with one the
                            // text took every press on a link, and a long press
                            // there opened the link instead of the menu)
                            LinkTaps {
                                row: msg
                                enabled: !msg.selecting
                                onTapped: linkTapped(link)
                            }
                            text: {
                                if (codeShown) return ""
                                // refused by restricted mode's trust requirement
                                // (the core's utd_cause): why, never "waiting"
                                //: placeholder line in a chat: a message restricted mode does not show, sent from a device its owner did not verify
                                //% "From a device its owner has not verified. Not shown in restricted mode."
                                if (msgType === "utd" && model.utd_cause === "unsigned_device") return qsTrId("rustrx-la-utd-unsigned-device")
                                //: placeholder line in a chat: a message restricted mode does not show, its sending device cannot be checked (deleted, or not known yet)
                                //% "From a device that cannot be checked. Not shown in restricted mode."
                                if (msgType === "utd" && model.utd_cause === "unknown_device") return qsTrId("rustrx-la-utd-unknown-device")
                                //: placeholder line in a chat: a message restricted mode does not show, its sender's verified identity changed
                                //% "From someone whose verified identity changed. Not shown in restricted mode."
                                if (msgType === "utd" && model.utd_cause === "identity_changed") return qsTrId("rustrx-la-utd-identity-changed")
                                //% "Waiting for the key to decrypt this message"
                                if (msgType === "utd") return qsTrId("rustrx-la-utd")
                                //% "Message removed"
                                if (msgType === "redacted") return qsTrId("rustrx-la-redacted")
                                // the SDK could not read it (the core's "unreadable"):
                                // a line, never an empty row
                                //: placeholder line in a chat for a message whose form Rustrx cannot read (another client shows it)
                                //% "A message Rustrx can't read"
                                if (msgType === "unknown" && model.unreadable === true) return qsTrId("rustrx-la-unreadable")
                                if (msgType === "audio") {
                                    var state = playing ? "⏸ " : "▶ "
                                    var len = player && player.duration > 0 ? player.duration : (model.duration || 0)
                                    var pos = player && player.playbackState !== Audio.StoppedState
                                              ? Format.formatDuration(player.position / 1000, Formatter.DurationShort) + " / " : ""
                                    // a voice message by its kind, not its file name (one's
                                    // own is voice-<ms>.ogg), whoever sent it (0.9.4, F44)
                                    //: a voice message in the chat, before its length (Voice message 0:21)
                                    //% "Voice message"
                                    var name = msg.voice ? qsTrId("rustrx-la-voice-message") : (model.filename || model.body || "")
                                    return state + name + (len > 0 ? "  " + pos + Format.formatDuration(len / 1000, Formatter.DurationShort) : "")
                                }
                                if (msgType === "file") {
                                    var size = model.size ? " (" + Format.formatFileSize(model.size) + ")" : ""
                                    return (model.filename || model.body || "") + size
                                }
                                // a live location: whether it runs and until when,
                                // then its newest position as a place's
                                if (msgType === "location" && model.live_until) {
                                    var livePlace = Markup.placeText(model.geo_uri)
                                    var liveState = Live.running(model.live, model.live_until, app.now)
                                            //: a live location share in the chat; %1 the time it ends, e.g. 14:30
                                            //% "Live location until %1"
                                            ? qsTrId("rustrx-la-live-row-until").arg(Format.formatDate(new Date(model.live_until), Formatter.TimeValue))
                                            //% "Live location ended"
                                            : qsTrId("rustrx-la-live-row-ended")
                                    var liveNext = livePlace
                                            ? livePlace + "\n" + qsTrId("rustrx-la-location-open")
                                            //: a live location share that has sent no position yet
                                            //% "No position yet"
                                            : qsTrId("rustrx-la-live-row-none")
                                    return liveState + (livePlace || (Live.running(model.live, model.live_until, app.now)) ? "\n" + liveNext : "")
                                }
                                // a place: its coordinates, not the event's text (a
                                // client's own words around the geo: URI)
                                //: a shared location, tap opens it in a maps app
                                //% "Location (tap to open)"
                                if (msgType === "location") return (Markup.placeText(model.geo_uri) || model.body || "") + "\n" + qsTrId("rustrx-la-location-open")
                                //% "Verification request"
                                if (msgType === "verification") return qsTrId("rustrx-la-verification-request")
                                // the model renders plain bodies (body_html) once
                                //: in place of a message (or its quote) whose formatting is too long to draw
                                //% "Message too long to show"
                                if (tooLongToShow) return qsTrId("rustrx-la-too-long")
                                if (msgType === "emote") return model.body_html
                                // mention pills in their people's colours
                                if (codeInline) return CodeBlocks.richText(SenderColours.colourMentions(spoilersShown.length ? spoilersShown : htmlText, app.senderColours),
                                                                           msg.codeLook())
                                if (htmlText.length) return SenderColours.colourMentions(spoilersShown.length ? spoilersShown : htmlText, app.senderColours)
                                if (msgType === "text" || msgType === "notice") return model.body_html
                                return model.body || ""
                            }
                        }
                        // a text with code: its parts, each block in its box
                        Loader {
                            id: codeText
                            active: codeShown
                            visible: active
                            sourceComponent: Component {
                                MessageText {
                                    html: htmlText.length ? SenderColours.colourMentions(spoilersShown.length ? spoilersShown : htmlText, app.senderColours)
                                                          : (model.body_html || "")
                                    maxWidth: innerMax - bodyRow.lead
                                    color: mainColor
                                    fontSize: fontMedium
                                    codeSize: fontExtraSmall
                                    codeLook: msg.codeLook()
                                    codePad: padSmall
                                    codeRadius: Theme.paddingSmall
                                    row: msg
                                    tapsEnabled: !msg.selecting
                                    onLinkTapped: msg.linkTapped(link)
                                }
                            }
                        }
                        // a voice message's speed, once its player is there:
                        // a tap goes 1×, 1.25×, 1.5×, 2× (for every voice
                        // message, kept); its taps are its own, not the row's
                        Loader {
                            id: speedToggle
                            active: voice && audioUsed
                            visible: active
                            anchors.verticalCenter: parent.verticalCenter
                            sourceComponent: Component {
                                MouseArea {
                                    width: speedLabel.implicitWidth + 2 * Theme.paddingMedium
                                    height: Math.max(speedLabel.implicitHeight, body.height)
                                    onClicked: msg.nextVoiceRate()
                                    Label {
                                        id: speedLabel
                                        anchors.centerIn: parent
                                        font.pixelSize: fontSmall
                                        color: parent.pressed ? Theme.highlightColor : dimColor
                                        text: app.voiceRate + "×"
                                    }
                                }
                            }
                        }
                    }

                    // a voice message's or sound's seek bar (MediaSeek), the
                    // bubble's full width, so a tap can pick a place finely
                    Loader {
                        active: msgType === "audio"
                        width: innerMax
                        sourceComponent: MediaSeek {
                            player: msg.player
                            length: model.duration || 0
                            enabled: !msg.selecting && eventId.length > 0
                            onSeekTo: msg.seekAudio(ms)
                        }
                    }

                    // a folded message's "Show more", unfolded its "Show less":
                    // a link as "edited" in the details is one
                    Label {
                        visible: !codeShown && body.foldable && (body.truncated || (unfolded && body.lineCount > Tunables.foldLines))
                        font.pixelSize: fontExtraSmall
                        color: dimColor
                        linkColor: Theme.secondaryHighlightColor
                        textFormat: Text.StyledText
                        text: "<a href=\"rustrx:fold\">" + Markup.escaped(unfolded
                                  //: under a long message shown whole: folds it again
                                  //% "Show less"
                                  ? qsTrId("rustrx-la-fold-less")
                                  //: under a long message shown folded: shows all of it
                                  //% "Show more"
                                  : qsTrId("rustrx-la-fold-more")) + "</a>"
                        LinkTaps {
                            row: msg
                            enabled: !msg.selecting
                            onTapped: unfolded = !unfolded
                        }
                    }

                    // the link's preview: the link's host, the page's title and
                    // its small picture, in a box as a reply's quote; a tap
                    // opens the link as a tap on it in the text does
                    Loader {
                        active: msg.linkCardShown
                        visible: active
                        sourceComponent: Component {
                            Item {
                                readonly property bool hasImage: !!msg.linkCard.image_path && cardImage.status !== Image.Error
                                readonly property real imageSide: Theme.itemSizeSmall
                                width: Math.min(Math.max(cardSite.implicitWidth, cardTitle.implicitWidth) + Tunables.barWidth + 3 * padSmall
                                                + (hasImage ? imageSide + padSmall : 0), innerMax)
                                height: Math.max(cardText.height, hasImage ? imageSide : 0) + 2 * padSmall
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: msg.linkTapped(msg.previewUrl)
                                    // the message's menu, as a long press on its link
                                    onPressAndHold: if (msg.menu) msg.openMenu()
                                }
                                Rectangle {
                                    anchors.fill: parent
                                    radius: Theme.paddingSmall
                                    color: Qt.rgba(0, 0, 0, Tunables.quoteShade)
                                }
                                Rectangle {
                                    width: Tunables.barWidth
                                    height: parent.height
                                    color: Theme.secondaryHighlightColor
                                }
                                Column {
                                    id: cardText
                                    x: Tunables.barWidth + padSmall
                                    y: padSmall
                                    width: parent.width - x - padSmall - (parent.hasImage ? parent.imageSide + padSmall : 0)
                                    // the link's own host, not the page's word for itself
                                    Label {
                                        id: cardSite
                                        textFormat: Text.PlainText
                                        width: parent.width
                                        text: msg.linkCard.site || ""
                                        truncationMode: TruncationMode.Fade
                                        font.pixelSize: fontExtraSmall
                                        color: Theme.secondaryHighlightColor
                                    }
                                    Label {
                                        id: cardTitle
                                        textFormat: Text.PlainText
                                        visible: text.length > 0
                                        width: parent.width
                                        text: msg.linkCard.title || ""
                                        wrapMode: Text.Wrap
                                        maximumLineCount: Tunables.quoteLines
                                        elide: Text.ElideRight
                                        font.pixelSize: fontExtraSmall
                                        color: Theme.secondaryColor
                                    }
                                }
                                Image {
                                    id: cardImage
                                    visible: parent.hasImage
                                    anchors { right: parent.right; rightMargin: padSmall; verticalCenter: parent.verticalCenter }
                                    width: parent.imageSide
                                    height: width
                                    asynchronous: true
                                    fillMode: Image.PreserveAspectCrop
                                    clip: true
                                    sourceSize.width: width
                                    sourceSize.height: height
                                    source: msg.linkCard.image_path ? rustrx.picture(msg.linkCard.image_path) : ""
                                }
                            }
                        }
                    }

                    // image, video thumbnail or sticker
                    Loader {
                        id: mediaBox
                        active: isMedia
                        visible: active
                        sourceComponent: Component {
                            Item {
                                readonly property real maxWidth: Math.min(innerMax, Math.min(msg.width, Screen.width) * Tunables.mediaMaxWidth)
                                // the picture as it shows, once loaded (upright: its turn
                                // applied): the sender's size may be the stored one of a
                                // turned video, and the box came out landscape around a
                                // portrait thumbnail (the author's find); before that the
                                // sender's size, else a guess
                                readonly property bool loaded: picture.status === Image.Ready
                                                               && picture.implicitWidth > 0 && picture.implicitHeight > 0
                                readonly property bool sized: loaded || !!(model.h && model.w)
                                readonly property real aspect: loaded ? picture.implicitHeight / picture.implicitWidth
                                                             : sized ? model.h / model.w : Tunables.mediaFallbackAspect
                                // a portrait one as narrow as it is: no empty sides
                                // beside it, and the rounded corners on its own
                                height: Math.min(maxWidth, Math.max(Theme.itemSizeLarge, maxWidth * aspect))
                                width: sized ? Math.min(maxWidth, height / aspect) : maxWidth
                                layer.enabled: bubble.bare && msg.pictureRounding === "layer"
                                layer.effect: RoundMask { radiusPx: bubble.round }

                                // without a bubble: a shade where it is still loading
                                Rectangle {
                                    visible: bubble.bare && picture.status !== Image.Ready && !blur.shown
                                    anchors.fill: parent
                                    color: Theme.rgba(Theme.primaryColor, Theme.opacityFaint / 2)
                                }
                                // the sender's blurhash until the picture is there, stretched to
                                // its box (a small square from rxblur, Blurhash.h); not behind one
                                // that failed, which looks as before
                                Image {
                                    id: blur
                                    readonly property bool waiting: picture.status === Image.Null || picture.status === Image.Loading
                                    // there or on its way (no flash of the shade or the name meanwhile)
                                    readonly property bool shown: waiting && !!model.blur_url && status !== Image.Error
                                    anchors.fill: parent
                                    visible: shown && status === Image.Ready
                                    source: waiting && model.blur_url ? model.blur_url : ""
                                    fillMode: Image.Stretch
                                    smooth: true
                                }

                                Image {
                                    id: picture
                                    // a thumbnail Qt cannot read (a format without its
                                    // image plugin): the picture itself instead
                                    property bool thumbFailed
                                    anchors.fill: parent
                                    asynchronous: true
                                    autoTransform: true
                                    fillMode: Image.PreserveAspectFit
                                    // a video's own file is no picture: only its thumbnail
                                    source: !thumbFailed && model.thumb_path && model.thumb_path.length ? rustrx.picture(model.thumb_path)
                                          : msgType !== "video" && model.media_path && model.media_path.length
                                            ? rustrx.picture(model.media_path) : ""
                                    onStatusChanged: {
                                        // (a picture still on its way has no event to fetch by)
                                        if (status !== Image.Error || thumbFailed || msgType === "video" || !eventId.length) return
                                        if (!(model.thumb_path && model.thumb_path.length)) return
                                        thumbFailed = true
                                        if (!(model.media_path && model.media_path.length) && !msg.largeWaits) rustrx.getMedia(roomId, eventId, false)
                                    }
                                    // what the bubble's width comes to in portrait: decoded once
                                    sourceSize.width: Math.round(Screen.width * Tunables.mediaMaxWidth)
                                    // under a moving GIF (a transparent one showed the still through)
                                    opacity: gif.item && gif.item.status === Image.Ready ? 0 : 1
                                }
                                // a GIF that moves: the full file, over the still; made
                                // only for a GIF whose file is in (audit T5). Qt 5.6's
                                // AnimatedImage ignores sourceSize: its frames decode at
                                // the GIF's own size (audit T15)
                                Loader {
                                    id: gif
                                    anchors.fill: parent
                                    active: isGif && !!(model.media_path && model.media_path.length)
                                    sourceComponent: Component {
                                        AnimatedImage {
                                            visible: status === Image.Ready
                                            asynchronous: true
                                            cache: false
                                            fillMode: Image.PreserveAspectFit
                                            source: rustrx.picture(model.media_path)
                                            playing: msg.gifRun
                                            paused: msg.gifRun && msg.listMoving
                                            // frameCount as a property that notifies: Qt 5.6's has
                                            // no signal, and a binding on it wrote two warning lines
                                            // per GIF row; read in the handlers instead
                                            property int frames
                                            onStatusChanged: frames = frameCount
                                            // no looping: it stops on its last frame
                                            onCurrentFrameChanged: {
                                                frames = frameCount
                                                if (!app.settings.gifLoop && frames > 1 && currentFrame === frames - 1) msg.gifDone = true
                                            }
                                            // one that ends by itself (its own loop count) counts as done; looping, it starts again
                                            onPlayingChanged: if (!playing && msg.gifWanted) {
                                                msg.gifDone = true
                                                if (app.settings.gifLoop) gifAgain.restart()
                                            }
                                            Timer { id: gifAgain; interval: 0; onTriggered: msg.gifDone = false }
                                        }
                                    }
                                }
                                Binding { target: msg; property: "gifAnimating"; value: !!gif.item && gif.item.visible && gif.item.playing && gif.item.frames > 1 }
                                Binding { target: msg; property: "gifFrames"; value: gif.item ? gif.item.frames : 0 }
                                // a GIF standing still says what it is, so a tap is expected to play it
                                Rectangle {
                                    visible: isGif && !msg.gifAnimating && msg.gifFrames !== 1
                                    anchors { left: parent.left; bottom: parent.bottom; margins: Theme.paddingSmall }
                                    width: gifMark.implicitWidth + 2 * Theme.paddingSmall
                                    height: gifMark.implicitHeight
                                    radius: Theme.paddingSmall
                                    color: Theme.rgba(Theme.overlayBackgroundColor, Theme.opacityOverlay)
                                    Label {
                                        id: gifMark
                                        anchors.centerIn: parent
                                        //: the mark on a GIF that is not moving; a tap plays it
                                        //% "GIF"
                                        text: qsTrId("rustrx-la-gif")
                                        font.pixelSize: fontExtraSmall
                                        font.bold: true
                                        color: Theme.primaryColor
                                    }
                                }
                                // a picture or video sent as a spoiler (MSC4193): a white
                                // box the size of its preview until a tap (the author,
                                // 12-07), over everything of it
                                Rectangle {
                                    visible: msg.spoilerCovered
                                    anchors.fill: parent
                                    z: 1
                                    color: "white"
                                }
                                // a video is told from a photo before the tap (0.8 audit, icons)
                                Image {
                                    // on its blur too (a video sent without a frame has nothing else)
                                    visible: msgType === "video" && !msg.held && (picture.status === Image.Ready || blur.visible)
                                    anchors.centerIn: parent
                                    readonly property real side: Math.min(parent.width, parent.height) > 2 * Theme.iconSizeLarge
                                                                 ? Theme.iconSizeLarge : Theme.iconSizeMedium
                                    width: side
                                    height: side
                                    sourceSize.width: side
                                    sourceSize.height: side
                                    source: visible ? "image://theme/icon-l-opaque-play" : ""
                                    opacity: msg.highlighted ? Theme.opacityHigh : 1
                                }
                                Label {
                                    anchors.centerIn: parent
                                    // over a blur only "Tap to load" or "Large file, tap to load", not the name while it loads
                                    visible: picture.status === Image.Error
                                             || !(model.thumb_path && model.thumb_path.length) && !(model.media_path && model.media_path.length)
                                                && (msg.held || msg.largeWaits || !blur.shown)
                                    text: msg.held
                                          //: in place of a picture or video not loaded by the setting "Load pictures and videos automatically"; a tap loads it
                                          //% "Tap to load"
                                          ? qsTrId("rustrx-la-tap-to-load")
                                          //: in place of a picture above the size fetched by itself; a tap fetches it
                                          //% "Large file, tap to load"
                                          : msg.largeWaits ? qsTrId("rustrx-la-large-file") : (model.body || "")
                                    color: dimColor
                                    font.pixelSize: fontSmall
                                }
                            }
                        }
                    }

                    // a gallery message's pictures and videos (MSC4274)
                    Loader {
                        id: galleryBox
                        active: isGallery
                        visible: active
                        sourceComponent: Component {
                            GalleryGrid {
                                items: model.items || []
                                thumbs: model.gallery_thumbs || []
                                media: model.gallery_media || []
                                roomId: msg.roomId
                                eventId: msg.eventId
                                held: msg.held
                                covered: msg.spoilerCovered
                                maxWidth: Math.min(innerMax, Math.min(msg.width, Screen.width) * Tunables.mediaMaxWidth)
                                dimColor: msg.dimColor
                                highlighted: msg.highlighted
                                fontSize: fontSmall
                            }
                        }
                    }

                    // a poll: one line per answer with its votes; a tap votes
                    // (or changes the vote, pollVote) while it is open
                    Loader {
                        active: msgType === "poll"
                        visible: active
                        sourceComponent: Component {
                            Column {
                                width: innerMax
                                Repeater {
                                    model: msgType === "poll" && msg.pollAnswers ? msg.pollAnswers : []
                                    BackgroundItem {
                                        width: parent.width
                                        height: Theme.itemSizeExtraSmall
                                        enabled: !msg.pollEnded
                                        onClicked: msg.pollVote(modelData.id)
                                        Rectangle {
                                            anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                                            height: parent.height - Theme.paddingSmall
                                            visible: msg.pollCountsShown
                                            width: parent.width * (msg.pollTotal > 0 ? modelData.count / msg.pollTotal : 0)
                                            radius: Theme.paddingSmall
                                            color: Theme.rgba(modelData.mine ? Theme.highlightColor : Theme.primaryColor, Theme.opacityFaint)
                                        }
                                        Label {
                                            anchors { left: parent.left; leftMargin: Theme.paddingSmall; verticalCenter: parent.verticalCenter }
                                            width: parent.width - countLabel.width - 2 * Theme.paddingSmall
                                            truncationMode: TruncationMode.Fade
                                            text: (modelData.mine ? "✓ " : "") + modelData.text
                                            color: modelData.mine ? Theme.highlightColor : Theme.primaryColor
                                            font.pixelSize: fontSmall
                                        }
                                        Label {
                                            id: countLabel
                                            anchors { right: parent.right; rightMargin: Theme.paddingSmall; verticalCenter: parent.verticalCenter }
                                            text: msg.pollCountsShown ? modelData.count : ""
                                            color: Theme.secondaryColor
                                            font.pixelSize: fontSmall
                                        }
                                    }
                                }
                                Label {
                                    visible: msg.pollEnded
                                    //% "The poll has ended"
                                    text: qsTrId("rustrx-la-poll-ended")
                                    font.pixelSize: fontExtraSmall
                                    color: dimColor
                                }
                            }
                        }
                    }

                    // the text sent with a picture, a video or a file
                    Loader {
                        id: captionBox
                        active: !!(model.caption && model.caption.length)
                        visible: active
                        sourceComponent: Component {
                            Label {
                                width: Math.min(implicitWidth, innerMax)
                                font.pixelSize: fontMedium
                                wrapMode: Text.Wrap
                                textFormat: Text.StyledText
                                text: model.caption_html
                                color: mainColor
                                linkColor: Theme.secondaryHighlightColor
                                LinkTaps {
                                    row: msg
                                    enabled: !msg.selecting
                                    onTapped: app.openLink(link)
                                }
                            }
                        }
                    }

                    // an upload on its way: how much of the file is at the server
                    // with a cross beside it that stops the upload
                    Loader {
                        active: uploading
                        visible: active
                        sourceComponent: Component {
                            Item {
                                width: Math.min(innerMax, Math.min(msg.width, Screen.width) * Tunables.mediaMaxWidth)
                                height: cancelButton.height
                                Rectangle {
                                    anchors { left: parent.left; right: cancelButton.left; rightMargin: Theme.paddingSmall; verticalCenter: parent.verticalCenter }
                                    height: Theme.paddingSmall
                                    radius: height / 2
                                    color: Theme.rgba(Theme.primaryColor, Theme.opacityFaint)
                                    Rectangle {
                                        width: parent.width * uploadFraction
                                        height: parent.height
                                        radius: parent.radius
                                        color: Theme.highlightColor
                                    }
                                }
                                IconButton {
                                    id: cancelButton
                                    anchors.right: parent.right
                                    width: Theme.iconSizeMedium
                                    height: width
                                    icon.source: "image://theme/icon-m-clear"
                                    onClicked: msg.cancelUpload()
                                }
                            }
                        }
                    }

                    Loader {
                        readonly property real maxWidth: innerMax
                        readonly property real gap: Theme.paddingMedium
                        active: reactionList.length > 0
                        visible: active
                        sourceComponent: reactionPills
                    }
                    // a reply in a thread, here in the room's flow: the thread mark,
                    // a tap opens the thread
                    Loader {
                        active: !inThread && !!model.thread_root
                        visible: active
                        sourceComponent: Component {
                            BackgroundItem {
                                id: inThreadLine
                                width: Math.min(innerMax, inThreadRow.width + 2 * Theme.paddingSmall)
                                height: inThreadRow.height + Theme.paddingSmall
                                onClicked: msg.openThread(model.thread_root, false)
                                Row {
                                    id: inThreadRow
                                    x: Theme.paddingSmall
                                    spacing: Theme.paddingSmall
                                    // the thread mark: one icon in one size everywhere (0.8 audit, icons)
                                    Icon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: Theme.iconSizeSmall
                                        height: width
                                        sourceSize.width: width
                                        sourceSize.height: height
                                        source: "image://theme/icon-s-chat"
                                        color: inThreadLine.highlighted ? Theme.highlightColor : Theme.secondaryHighlightColor
                                    }
                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        font.pixelSize: fontExtraSmall
                                        color: inThreadLine.highlighted ? Theme.highlightColor : Theme.secondaryHighlightColor
                                        //% "in a thread"
                                        text: qsTrId("rustrx-la-in-thread")
                                    }
                                }
                            }
                        }
                    }

                    // the replies in this message's thread: a tap opens it
                    Loader {
                        active: !inThread && threadSummary !== null && threadSummary.count > 0
                        visible: active
                        sourceComponent: Component {
                            BackgroundItem {
                                id: threadLine
                                width: Math.min(innerMax, threadRow.width + 2 * Theme.paddingSmall)
                                height: threadRow.height + 2 * Theme.paddingSmall
                                onClicked: msg.openThread(msg.eventId, false)
                                Row {
                                    id: threadRow
                                    x: Theme.paddingSmall
                                    y: Theme.paddingSmall
                                    spacing: Theme.paddingSmall
                                    // the thread mark, as above
                                    Icon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: Theme.iconSizeSmall
                                        height: width
                                        sourceSize.width: width
                                        sourceSize.height: height
                                        source: "image://theme/icon-s-chat"
                                        color: Theme.highlightColor
                                    }
                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: Math.min(implicitWidth, innerMax - Theme.iconSizeSmall - 3 * Theme.paddingSmall)
                                        truncationMode: TruncationMode.Fade
                                        font.pixelSize: fontExtraSmall
                                        color: threadLine.highlighted ? Theme.highlightColor : Theme.secondaryHighlightColor
                                        textFormat: Text.StyledText
                                        text: {
                                            if (!threadSummary) return ""
                                            //: %n replies in a thread
                                            //% "%n replies"
                                            var t = qsTrId("rustrx-la-thread-replies", threadSummary.count)
                                            //: a thread has replies not read yet
                                            //% "new replies"
                                            if (threadUnread) t += " · <b><font color=\"" + Theme.highlightColor + "\">" + qsTrId("rustrx-la-thread-unread") + "</font></b>"
                                            // "sender: text", rendered by the model
                                            if (threadSummary.latest_sender_name) t += " · " + SenderColours.colourLead(model.thread_html || "", threadSummary.latest_sender_name,
                                                                                                                       threadSummary.latest_sender, app.senderColours)
                                            return t
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // a message the server did not take, said plainly in the
                    // error colour; a tap sends it again (0.8 audit, item 6)
                    Loader {
                        active: failed
                        visible: active
                        x: parent.width - width
                        sourceComponent: Component {
                            Row {
                                spacing: Theme.paddingSmall
                                Icon {
                                    id: failedMark
                                    anchors.verticalCenter: parent.verticalCenter
                                    source: "image://theme/icon-s-warning"
                                    color: Theme.errorColor
                                }
                                Label {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Math.min(implicitWidth, innerMax - failedMark.width - parent.spacing)
                                    wrapMode: Text.Wrap
                                    font.pixelSize: fontExtraSmall
                                    color: Theme.errorColor
                                    text: msg.tooLarge
                                          //% "Not sent: larger than your server takes."
                                          ? qsTrId("rustrx-la-not-sent-too-large")
                                          : msg.encryptionFailed
                                          //: a message not sent: the server gave no answer to the key requests that encrypt it for the people in the room
                                          //% "Could not set up encryption with the other side, the server did not answer"
                                          ? qsTrId("rustrx-la-not-sent-encryption")
                                          : msg.identityChanged
                                          //: a message not sent: someone the user verified has new encryption keys; the message's menu opens their page (verify again or withdraw the verification)
                                          //% "Not sent: someone you verified has a new identity. Open their page from this message's menu, verify them again or withdraw the verification, then send again."
                                          ? qsTrId("rustrx-la-not-sent-identity")
                                          // restricted mode offers no Send anyway: its own words
                                          : msg.unsignedDevice && msg.ownDevicesOnly && rustrx.restrictedMode
                                          //: restricted mode: a message not sent: one of the user's own other sessions is not verified; keep the path as the settings show it
                                          //% "Not sent: one of your own sessions is not verified. Verify or sign it out under Settings > Accounts > Devices."
                                          ? qsTrId("rustrx-la-not-sent-own-device-restricted")
                                          : msg.unsignedDevice && rustrx.restrictedMode && !msg.ownDevicesOnly
                                          //: restricted mode: a message not sent: someone the user verified has a device they did not verify themselves
                                          //% "Not sent: someone you verified has a device they did not verify. Ask them to verify it."
                                          ? qsTrId("rustrx-la-not-sent-unsigned-device-restricted")
                                          : msg.unsignedDevice && msg.ownDevicesOnly
                                          //: a message not sent: one of the user's own other sessions is not verified; keep the path as the settings show it
                                          //% "Not sent: one of your own sessions is not verified. Verify or sign it out under Settings > Accounts > Devices, or choose Send anyway in this message's menu."
                                          ? qsTrId("rustrx-la-not-sent-own-device")
                                          : msg.unsignedDevice
                                          //: a message not sent: someone the user verified has a device they did not verify themselves; the message's menu blocks it or sends anyway
                                          //% "Not sent: someone you verified has a device they did not verify. Block it or choose Send anyway in this message's menu."
                                          ? qsTrId("rustrx-la-not-sent-unsigned-device3")
                                          : msg.unverifiedPhone
                                          //: a message not sent in restricted mode: this phone is not verified yet; the message's menu has Verify this phone
                                          //% "Not sent: in restricted mode this phone must be verified first. Choose Verify this phone in this message's menu, then send again."
                                          ? qsTrId("rustrx-la-not-sent-unverified-phone")
                                          //% "Not sent. Tap to send again."
                                          : qsTrId("rustrx-la-not-sent-tap")
                                }
                            }
                        }
                    }

                    // a tap swaps the time line for the details and back, as
                    // Jolla Messages does: the shown one fades out (100 ms),
                    // the height follows (100 ms), the other fades in (100 ms)
                    SequentialAnimation {
                        id: detailsTurn
                        FadeAnimation { target: timeSlot; to: 0; duration: 100 }
                        ScriptAction { script: msg.showDetails = !msg.showDetails }
                        PauseAnimation { duration: 100 }
                        FadeAnimation { target: timeSlot; to: 1; duration: 100 }
                    }
                    Connections {
                        target: msg
                        onTurnDetails: detailsTurn.restart()
                    }
                    Item {
                        id: timeSlot
                        readonly property Item shown: msg.showDetails && detailsLoader.item ? detailsLoader.item : stateRow
                        x: parent.width - width
                        width: shown.width
                        height: shown.height
                        // only while it turns: a picture or a reaction
                        // changes the row's height at once, as before
                        Behavior on height {
                            enabled: detailsTurn.running
                            NumberAnimation { duration: 100; easing.type: Easing.InOutQuad }
                        }
                        Loader {
                            id: detailsLoader
                            readonly property real maxWidth: inner.lineMax
                            active: msg.showDetails
                            sourceComponent: detailsBlock
                        }

                        // the time and the message's state, at the bubble's right
                        // edge: a spinner while its file opens or saves, a warning
                        // mark on a message from an unverified device
                        Row {
                            id: stateRow
                            visible: !msg.showDetails
                            spacing: Theme.paddingSmall
                            readonly property real markSize: Math.round(fontExtraSmall * Tunables.emojiScale)
                            // the room left to the time's words, the checks and the
                            // readers' names: the names are cut first
                            readonly property real marksWidth: (busyMark.active ? busyMark.width + spacing : 0)
                                                               + (shieldMark.active ? shieldMark.width + spacing : 0)
                                                               + (sendMark.active ? sendMark.width + spacing : 0)
                            // both made only when shown (audit T5)
                            Loader {
                                id: busyMark
                                active: msg.busy
                                visible: active
                                anchors.verticalCenter: parent.verticalCenter
                                sourceComponent: Component {
                                    BusyIndicator {
                                        size: BusyIndicatorSize.ExtraSmall
                                        running: true
                                    }
                                }
                            }
                            Loader {
                                id: shieldMark
                                active: msg.unverified
                                visible: active
                                anchors.verticalCenter: parent.verticalCenter
                                width: stateRow.markSize
                                height: width
                                sourceComponent: Component {
                                    Icon {
                                        sourceSize.width: width
                                        sourceSize.height: height
                                        source: "image://theme/icon-s-high-importance"
                                        color: Theme.errorColor
                                    }
                                }
                            }
                            Label {
                                id: timeWords
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.max(0, Math.min(implicitWidth, inner.lineMax - stateRow.marksWidth))
                                truncationMode: TruncationMode.Fade
                                font.pixelSize: fontTiny
                                color: dimColor
                                textFormat: readByText && !own ? Text.StyledText : Text.PlainText
                                text: {
                                    var t = rustrx.formatTime(model.ts)
                                    if (uploading)
                                        //: a file on its way to the server, %1 how much of it, in percent
                                        //% "uploading %1 %"
                                        t += " · " + qsTrId("rustrx-la-uploading").arg(Math.round(uploadFraction * 100))
                                    //% "edited"
                                    if (model.edited) t += " · " + qsTrId("rustrx-la-edited")
                                    // sent in clear in an encrypted room: said as such, as
                                    // the details do (the author, 12-02)
                                    if (model.shield === "red:SentInClear")
                                        t += " · " + qsTrId("rustrx-la-details-clear")
                                    else if (msg.unverified)
                                        //: a message from a device the sender has not verified
                                        //% "unverified device"
                                        t += " · " + qsTrId("rustrx-la-shield-red")
                                    // its key came with the history shared at the invitation (MSC4268)
                                    else if (Details.trust(model.shield, null, model.shared_by) === "shared")
                                        //: a message whose key came with the room's earlier history, which a member shared when inviting you; %1 their name
                                        //% "shared by %1"
                                        t += " · " + qsTrId("rustrx-la-shared-by").arg(model.shared_by_name || model.shared_by)
                                    // no "not verifiable" here: the SDK's only grey shield is
                                    // a key from Key-Backup or forwarded, one's own requests
                                    // included; the details still say it (0.9.4, F40)
                                    // another's: the names in their colours, the line is
                                    // styled text then, all of it escaped (one's own: the
                                    // names after the checks, readerNames)
                                    if (readByText && !own)
                                        //: %1 the names of the people whose read receipt sits on this message
                                        //% "read by %1"
                                        return Markup.escaped(t) + " · " + Markup.escaped(qsTrId("rustrx-la-read-by")).arg(readByNames)
                                    return t
                                }
                            }
                            // one's own: the clock or the checks (the author, 12-03),
                            // the height of the time's digits, white as he asked
                            // (primaryColor: the own line's dim colour is a tint of
                            // the highlight), the read ones in the security ring's green
                            Loader {
                                id: sendMark
                                readonly property string state_: Details.sendMark({ is_own: model.is_own, send_state: model.send_state,
                                                                                    local_echo: model.local_echo }, index, msg.readFrom)
                                active: state_.length > 0
                                visible: active
                                anchors.verticalCenter: parent.verticalCenter
                                sourceComponent: Component {
                                    SendMark {
                                        state_: sendMark.state_
                                        size: Math.round(fontTiny * 0.7)
                                        color: state_ === "read" ? app.okColour : Theme.primaryColor
                                    }
                                }
                            }
                            // one's own: who read it, in their colours, cut at the line's end
                            Label {
                                id: readerNames
                                visible: own && readByText
                                anchors.verticalCenter: parent.verticalCenter
                                width: visible ? Math.max(0, Math.min(implicitWidth, inner.lineMax - stateRow.marksWidth
                                                                      - timeWords.width - stateRow.spacing)) : 0
                                truncationMode: TruncationMode.Fade
                                font.pixelSize: fontTiny
                                color: dimColor
                                textFormat: Text.StyledText
                                text: visible ? readByNames : ""
                            }
                        }
                    }
                }
            }
        }
    }

    // a group's sender picture (senderAvatar above): round as the avatar
    // corners setting; until a picture is there a circle in the person's
    // colour with their name's first letter. It comes by its mxc address
    // through the emote cache as the read markers' do (another's only:
    // one's own messages have none)
    Component {
        id: senderPicture
        Item {
            Rectangle {
                anchors.fill: parent
                radius: width * app.avatarRadius
                visible: !picture.ready
                color: msg.senderColour
                Label {
                    anchors.centerIn: parent
                    text: String(model.sender_name || String(model.sender || "").slice(1) || "?").charAt(0).toUpperCase()
                    font.pixelSize: Math.round(parent.height * 0.6)
                    color: Theme.colorScheme === Theme.DarkOnLight ? Theme.lightPrimaryColor : Theme.darkPrimaryColor
                }
            }
            Image {
                id: picture
                readonly property bool ready: status === Image.Ready
                readonly property var person: ({ file: "", avatar: model.sender_avatar || "" })
                readonly property string file: {
                    app.markerPictures
                    return ReadMarkers.file(person, function (mxc) { return app.markerFile(mxc) })
                }
                anchors.fill: parent
                visible: ready
                asynchronous: true
                fillMode: Image.PreserveAspectCrop
                sourceSize.width: width
                sourceSize.height: height
                source: !file ? ""
                        : app.avatarRadius > 0
                          ? "image://rxavatar/" + file + "?v=0&r=" + Math.round(app.avatarRadius * 1000)
                          : rustrx.picture(file)
            }
            // a tap opens the person's page (last active, devices; the
            // author, 12-07); a long press the row's menu, as anywhere
            MouseArea {
                anchors.fill: parent
                enabled: !msg.selecting && !!model.sender
                onClicked: pageStack.push(Qt.resolvedUrl("../pages/UserPage.qml"),
                                          { userId: model.sender, roomId: msg.roomId, name: model.sender_name || "" })
                onPressAndHold: if (msg.menu) msg.openMenu()
            }
        }
    }

    // the readers' pictures (readMarkers above): round as the avatar
    // corners setting, the name's first letter until a picture is there;
    // the first is nearest the bubble and on top of the next
    Component {
        id: readMarkerRow
        Item {
            id: cluster
            readonly property var people: parent ? parent.people : []
            readonly property real size: Math.round(Theme.fontSizeExtraSmall)
            readonly property real step: size - Math.round(size / 4)
            readonly property real gap: parent ? parent.gap : 0
            // "+N" measured at its widest, so the count fitting does not
            // depend on itself
            readonly property int shown: ReadMarkers.fit(people.length, parent ? parent.room : 0, size, step,
                                                         widestMore.width, gap, 5)
            readonly property bool more: shown < people.length
            readonly property real picturesWidth: size + (shown - 1) * step
            width: picturesWidth + (more ? gap + moreLabel.width : 0)
            height: size
            function moreText(n) {
                //: beside the readers' pictures at a message: %1 how many more people read up to it
                //% "+%1"
                return qsTrId("rustrx-la-read-markers-more").arg(n)
            }
            TextMetrics {
                id: widestMore
                font.pixelSize: Theme.fontSizeTiny
                text: cluster.moreText(cluster.people.length)
            }

            Repeater {
                model: cluster.shown
                Item {
                    readonly property var person: cluster.people[index]
                    // the pictures from the bubble outwards
                    x: own ? cluster.width - cluster.size - index * cluster.step : index * cluster.step
                    z: cluster.shown - index
                    width: cluster.size
                    height: width
                    Rectangle {
                        anchors.fill: parent
                        radius: width * app.avatarRadius
                        visible: !picture.ready
                        color: Theme.rgba(Theme.primaryColor, Theme.opacityFaint)
                        Label {
                            anchors.centerIn: parent
                            text: String(person.name || String(person.user_id || "").slice(1) || "?").charAt(0).toUpperCase()
                            font.pixelSize: Math.round(cluster.size * 0.6)
                            color: Theme.primaryColor
                        }
                    }
                    Image {
                        id: picture
                        readonly property bool ready: status === Image.Ready
                        readonly property string file: {
                            app.markerPictures
                            return ReadMarkers.file(person, function (mxc) { return app.markerFile(mxc) })
                        }
                        anchors.fill: parent
                        visible: ready
                        asynchronous: true
                        fillMode: Image.PreserveAspectCrop
                        sourceSize.width: cluster.size
                        sourceSize.height: cluster.size
                        // rounded once in the provider, as the room list's
                        source: !file ? ""
                                : app.avatarRadius > 0
                                  ? "image://rxavatar/" + file + "?v=" + (person.v || 0) + "&r=" + Math.round(app.avatarRadius * 1000)
                                  : rustrx.picture(file)
                    }
                }
            }
            Label {
                id: moreLabel
                visible: cluster.more
                x: own ? 0 : cluster.picturesWidth + cluster.gap
                anchors.verticalCenter: parent.verticalCenter
                font.pixelSize: Theme.fontSizeTiny
                color: Theme.secondaryColor
                text: cluster.moreText(cluster.people.length - cluster.shown)
            }
        }
    }

    // a message's details, in place of its time line (a tap, Jolla Messages'
    // pattern), one line each where it applies, at the bubble's right edge
    // as the time line: the full date and time, the sender's Matrix ID, an
    // own message's state, its encryption in words, "edited" (a tap opens
    // the edit history, the look of a link in the text), and who read it,
    // wrapped. The Loader gives the widest a line gets
    Component {
        id: detailsBlock
        Column {
            id: detailsColumn
            readonly property real maxWidth: parent ? parent.maxWidth : 0
            spacing: Theme.paddingSmall
            // "edited" opens the history as the menu's Edit history does
            property QtObject actions: MessageActions { }
            readonly property var readers: app.showReadBy && model.read_by ? model.read_by : []
            // read as they open; the read state again as rows come in
            readonly property string trust: Details.trust(model.shield, rustrx.roomInfo(roomId).encrypted, model.shared_by)
            // the time line's green checks in words: the model's
            // othersReadFrom moves with every receipt and row
            readonly property bool read: own && model.send_state === "sent" && msg.readFrom >= 0 && index >= msg.readFrom
            Label {
                x: parent.width - width
                width: Math.min(implicitWidth, detailsColumn.maxWidth)
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignRight
                font.pixelSize: fontExtraSmall
                color: dimColor
                text: {
                    var d = new Date(model.ts)
                    var date = Format.formatDate(d, Details.withYear(model.ts, Date.now()) ? Formatter.DateFull : Formatter.DateFullWithoutYear)
                    //: a message's date and time in its details (a tap on the message): %1 the date, %2 the time
                    //% "%1 %2"
                    return qsTrId("rustrx-la-details-date-time").arg(date).arg(rustrx.formatTime(model.ts))
                }
            }
            Label {
                x: parent.width - width
                width: Math.min(implicitWidth, detailsColumn.maxWidth)
                wrapMode: Text.WrapAnywhere
                horizontalAlignment: Text.AlignRight
                font.pixelSize: fontExtraSmall
                // the sender's Matrix ID in their colour, one's own too
                color: personColour || dimColor
                text: model.sender || ""
            }
            Label {
                visible: own
                x: parent.width - width
                width: Math.min(implicitWidth, detailsColumn.maxWidth)
                horizontalAlignment: Text.AlignRight
                font.pixelSize: fontExtraSmall
                color: dimColor
                //: an own message's state in its details: not on the server yet
                //% "sending"
                text: model.send_state === "sending" ? qsTrId("rustrx-la-sending")
                      //: an own message's state in its details: another member has read it
                      //% "read"
                      : detailsColumn.read ? qsTrId("rustrx-la-details-read")
                      //: an own message's state in its details: on the server, not read yet
                      //% "sent"
                      : qsTrId("rustrx-la-details-sent")
            }
            // the warning mark stays with its words, as in the time line
            Row {
                visible: detailsColumn.trust.length > 0
                x: parent.width - width
                spacing: Theme.paddingSmall
                Icon {
                    visible: detailsColumn.trust === "unverified"
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.round(fontExtraSmall * Tunables.emojiScale)
                    height: width
                    sourceSize.width: width
                    sourceSize.height: height
                    source: "image://theme/icon-s-high-importance"
                    color: Theme.errorColor
                }
                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, detailsColumn.maxWidth)
                    wrapMode: Text.Wrap
                    // a wrapped line ends at the right, as the others there
                    horizontalAlignment: Text.AlignRight
                    font.pixelSize: fontExtraSmall
                    color: dimColor
                    text: detailsColumn.trust === "unverified" ? qsTrId("rustrx-la-shield-red")
                          //: authenticity cannot be checked (e.g. a key from backup)
                          //% "not verifiable"
                          : detailsColumn.trust === "unverifiable" ? qsTrId("rustrx-la-shield-grey")
                          //: a message's details: its key came with the room's earlier history, which a member shared when inviting you; %1 their name and user ID, like Anna (@anna:example.org)
                          //% "shared by %1 when you joined"
                          : detailsColumn.trust === "shared" ? qsTrId("rustrx-la-details-shared-by")
                                                               .arg((model.shared_by_name || "") + " (" + (model.shared_by || "") + ")")
                          //: a message's details: it was sent encrypted
                          //% "encrypted"
                          : detailsColumn.trust === "encrypted" ? qsTrId("rustrx-la-details-encrypted")
                          //: a message's details: it was sent without encryption
                          //% "not encrypted"
                          : qsTrId("rustrx-la-details-clear")
                }
            }
            // a bridge's file that came without its checksum (the core's
            // lenient read): shown and opened all the same, unchecked
            Label {
                visible: model.integrity_unchecked === true
                x: parent.width - width
                width: Math.min(implicitWidth, detailsColumn.maxWidth)
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignRight
                font.pixelSize: fontExtraSmall
                color: dimColor
                //: a message's details: its encrypted file came without the checksum that proves it unchanged
                //% "Integrity not checked: this file came without its checksum."
                text: qsTrId("rustrx-la-integrity-unchecked")
            }
            // a link, as links in the text look, so it reads as one to tap
            Label {
                visible: model.edited === true && msg.eventId.length > 0
                x: parent.width - width
                width: Math.min(implicitWidth, detailsColumn.maxWidth)
                horizontalAlignment: Text.AlignRight
                font.pixelSize: fontExtraSmall
                color: dimColor
                linkColor: Theme.secondaryHighlightColor
                textFormat: Text.StyledText
                text: "<a href=\"rustrx:history\">" + Markup.escaped(qsTrId("rustrx-la-edited")) + "</a>"
                LinkTaps {
                    row: msg
                    enabled: !msg.selecting
                    onTapped: detailsColumn.actions.run("history", { roomId: roomId, eventId: msg.eventId }, null, null)
                }
            }
            Label {
                visible: detailsColumn.readers.length > 0
                x: parent.width - width
                width: Math.min(implicitWidth, detailsColumn.maxWidth)
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignRight
                font.pixelSize: fontExtraSmall
                color: dimColor
                textFormat: Text.StyledText
                // each reader with the time of their receipt
                text: {
                    var ids = model.read_by_ids || [], names = model.read_by || []
                    var times = ReadMarkers.readTimes(ids, model.read_markers)
                    var out = []
                    for (var i = 0; i < names.length; i++)
                        out.push(SenderColours.styledName(names[i], ids[i] || "", app.senderColours)
                                 + (times[i] ? " " + Markup.escaped(msg.readTime(times[i])) : ""))
                    return Markup.escaped(qsTrId("rustrx-la-read-by")).arg(out.join(", "))
                }
            }
        }
    }
    // a receipt's time in the details: the time today, else the day too
    function readTime(ts) {
        var d = new Date(ts), now = new Date()
        if (d.toDateString() === now.toDateString()) return rustrx.formatTime(ts)
        return Format.formatDate(d, Details.withYear(ts, Date.now()) ? Formatter.DateMedium : Formatter.DateMediumWithoutYear)
               + " " + rustrx.formatTime(ts)
    }

    // the reaction pills, under a bubble or under a state line; the Loader
    // that shows them gives the widest they get and the space between them
    Component {
        id: reactionPills
        Flow {
            id: pills
            // the reactions' width in one line, summed from the chips
            // themselves, so the bubble is no wider than they need (a hidden
            // second set of labels measured it before, audit T5)
            property real oneLine
            function measure() {
                var w = 0
                for (var i = 0; i < pillRepeater.count; i++) {
                    var it = pillRepeater.itemAt(i)
                    if (it) w += (w > 0 ? spacing : 0) + it.width
                }
                oneLine = w
            }
            width: Math.min(parent ? parent.maxWidth : 0, oneLine)
            spacing: parent ? parent.gap : Theme.paddingMedium
            Repeater {
                id: pillRepeater
                model: reactionList
                onItemAdded: pills.measure()
                onItemRemoved: pills.measure()
                // a tap toggles our own reaction with this key; a long press
                // shows who reacted (all the message's reactions, from this one)
                Item {
                    width: chipRow.width
                    height: chipRow.height
                    onWidthChanged: pills.measure()
                    Row {
                        id: chipRow
                        spacing: Theme.paddingSmall / 2
                        // a custom emoji (its mxc address is the key)
                        Image {
                            visible: modelData.emote !== undefined
                            anchors.verticalCenter: parent.verticalCenter
                            height: visible ? chip.height : 0
                            width: height
                            fillMode: Image.PreserveAspectFit
                            sourceSize.height: chip.height
                            source: modelData.emote || ""
                        }
                        Label {
                            id: chip
                            textFormat: Text.StyledText
                            // label: the key as the model rendered it
                            text: (modelData.emote !== undefined ? "" : modelData.label + " ") + modelData.count
                            font.pixelSize: Theme.fontSizeExtraSmall
                            color: modelData.me ? Theme.highlightColor : Theme.secondaryColor
                        }
                    }
                    MouseArea {
                        anchors { fill: parent; margins: -Theme.paddingSmall }
                        onClicked: if (!msg.readOnly) rustrx.command({ cmd: "react", room_id: roomId, event_id: msg.eventId, key: modelData.key })
                        onPressAndHold: pageStack.push(Qt.resolvedUrl("../pages/ReactionsPage.qml"),
                                                       { roomId: roomId, reactions: reactionList, startKey: modelData.key })
                    }
                }
            }

        }
    }

    Component {
        id: contextMenu
        ContextMenu {
            id: msgMenu
            property QtObject actions: MessageActions { }
            // this message as the entries and the More… page see it, taken
            // once: the menu is made at each long press (Silica ListItem), and
            // a change to the row while it is open must not rebuild its lines
            property var info: ({ rows: {}, emotes: [] })
            property var entries: ({ direct: [], more: [] })
            Component.onCompleted: {
                info = msg.moreInfo()
                var rows = info.rows
                entries = MenuOrder.split(MenuOrder.parse(app.settings.messageMenuOrder),
                                          function (k) { return rows[k] || 0 },
                                          // the reactions' line, Cancel upload, Send again, Open their page or
                                          // Your devices, Send anyway, Block, Discard
                                          msg.menuRoom((reactionRow.shown ? 1 : 0) + (cancellable ? 1 : 0)
                                                       + (failed ? (tooLarge ? 1 : 2) : 0) + (refusedFor.length ? 1 : 0)
                                                       + (refusedDevices.length && !rustrx.restrictedMode ? 1 : 0) + (blockable.length ? 1 : 0)
                                                       + (unverifiedPhone ? 1 : 0)))
            }
            // the reactions first: the five most used at a tap, the menu
            // closes after one; "more" opens the emoji picker for this message
            Row {
                id: reactionRow
                // not visible: that is false until the menu shows
                readonly property bool shown: canReact && !failed && !cancellable
                visible: shown
                anchors.horizontalCenter: parent.horizontalCenter
                Repeater {
                    model: app.favouriteEmoji
                    BackgroundItem {
                        width: Theme.itemSizeSmall
                        height: Theme.itemSizeSmall
                        onClicked: {
                            var key = modelData
                            rustrx.command({ cmd: "react", room_id: roomId, event_id: msg.eventId, key: key })
                            msg.closeMenu()
                            // last: counting can reorder the five, and the
                            // Repeater then destroys this button mid-handler
                            app.countEmoji(key)
                        }
                        // a Twemoji picture where there is one
                        Image {
                            anchors.centerIn: parent
                            width: Theme.iconSizeMedium * Tunables.emojiGlyphScale
                            height: width
                            sourceSize.width: width
                            source: rustrx.emojiUrl(modelData)
                        }
                        // text that does not fit its square ends in "…" (the author's rule)
                        Label {
                            anchors.centerIn: parent
                            width: parent.width - 2 * Theme.paddingSmall
                            horizontalAlignment: Text.AlignHCenter
                            truncationMode: TruncationMode.Elide
                            visible: !rustrx.emojiUrl(modelData)
                            text: modelData
                            font.pixelSize: Theme.fontSizeLarge
                        }
                    }
                }
                IconButton {
                    width: Theme.itemSizeSmall
                    height: Theme.itemSizeSmall
                    icon.source: "image://theme/icon-m-add"
                    onClicked: {
                        var id = msg.eventId
                        // a state line already names who it is about
                        var t = canAct ? (model.sender_name || model.sender) + ": " + (model.body || "") : (model.body || "")
                        msg.closeMenu()
                        msg.reactMore(id, t)
                    }
                }
            }
            // a picture or file still going out: stop it
            MenuItem {
                visible: cancellable
                //% "Cancel upload"
                text: qsTrId("rustrx-me-cancel-upload")
                onClicked: msg.cancelUpload()
            }
            // a failed message, picture or file: send it again as it was, or
            // let it go
            MenuItem {
                visible: failed && !tooLarge
                //% "Send again"
                text: qsTrId("rustrx-me-send-again")
                onClicked: msg.resend(model.txn_id || "")
            }
            // refused for someone's identity or device: their page, with
            // Verify and Withdraw verification
            MenuItem {
                visible: msg.refusedFor.length > 0 && !msg.ownDevicesOnly
                //: a message not sent because of someone's identity or device: opens that person's page
                //% "Open their page"
                text: qsTrId("rustrx-me-open-their-page")
                onClicked: pageStack.push(Qt.resolvedUrl("../pages/UserPage.qml"), { userId: msg.refusedFor, roomId: roomId })
            }
            // refused for unverified devices: send to them anyway, by the
            // user's explicit choice (#11)
            // never in restricted mode (the core refuses it too)
            MenuItem {
                visible: msg.refusedDevices.length > 0 && !rustrx.restrictedMode
                //: a message not sent because of unverified devices: sends it to them anyway
                //% "Send anyway"
                text: qsTrId("rustrx-me-send-anyway")
                onClicked: msg.sendAnyway()
            }
            // restricted mode, this phone unverified: the way to verify it
            // (app.verifyThisPhone: another device or the recovery key)
            MenuItem {
                visible: msg.unverifiedPhone
                //% "Verify this phone"
                text: qsTrId("rustrx-bt-verify-device")
                onClicked: app.verifyThisPhone()
            }
            // refused for an unverified session of one's own: the own devices,
            // where it is verified or signed out
            MenuItem {
                visible: msg.ownDevicesOnly
                //: a message not sent because of an unverified session of the user's own: opens the user's own devices
                //% "Your devices"
                text: qsTrId("rustrx-me-own-devices")
                onClicked: pageStack.push(Qt.resolvedUrl("../pages/settings/DevicesPage.qml"))
            }
            // refused for devices someone verified did not verify: block them
            // (the person page's Block this device), then Send again
            MenuItem {
                visible: msg.blockable.length > 0
                //: a message not sent because someone verified has a device they did not verify: blocks that device (it gets no keys to your messages); %n the devices
                //% "Block the %n unverified devices"
                text: qsTrId("rustrx-me-block-unverified-devices", msg.blockable.length)
                onClicked: msg.blockDevices()
            }
            MenuItem {
                visible: failed
                //% "Discard"
                text: qsTrId("rustrx-me-discard")
                onClicked: rustrx.command({ cmd: "redact", room_id: roomId, txn_id: model.txn_id || "" })
            }
            // the entries in the user's order (menu-order.js): those above
            // "More…" here as far as they fit, the rest on the More… page
            Repeater {
                model: MenuOrder.lines(msgMenu.entries.direct, msgMenu.info.emotes)
                MenuItem {
                    text: msgMenu.actions.text(modelData.key, msgMenu.info, modelData.emote)
                    onClicked: msg.runEntry(modelData.key, modelData.emote, msgMenu.info, msgMenu.actions)
                }
            }
            MenuItem {
                //% "More…"
                text: qsTrId("rustrx-me-more")
                visible: !failed && msg.eventId.length > 0 && msgMenu.entries.more.length > 0
                onClicked: pageStack.push(Qt.resolvedUrl("../pages/MessageActionsPage.qml"),
                                          { info: msgMenu.info, keys: msgMenu.entries.more, row: msg,
                                            timeline: msg.ListView.view ? msg.ListView.view.model : null,
                                            inThread: inThread, mediaAutoload: mediaAutoload, linkPreviews: linkPreviews })
            }
        }
    }
}
