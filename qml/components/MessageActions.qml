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
import Sailfish.Silica 1.0

// What a message's menu entries are called and what those that need no
// row do, for the long-press menu, its More… page and the order page:
// the order (menu-order.js) puts any of them in either place. info is
// MessageDelegate.moreInfo(), a copy of the message. From the More… page
// (from) a page it opens takes the More… page's place and the rest go
// back to the chat; from the menu a page opens over the chat. The rows'
// own entries (Reply, Edit, Reply in thread, Save, removing one's own)
// are the delegate's and the More… page's, and Quote, which fills the
// chat's text field.
QtObject {
    function text(key, info, emote) {
        switch (key) {
        case "reply":
            //% "Reply"
            return qsTrId("rustrx-me-reply")
        case "thread":
            //% "Reply in thread"
            return qsTrId("rustrx-me-reply-thread")
        case "edit":
            if (info && info.captioned === false && info.editText === "" && !info.poll)
                //: a message's menu, on one's own picture, video or file without a caption
                //% "Add caption"
                return qsTrId("rustrx-me-add-caption")
            //% "Edit"
            return qsTrId("rustrx-me-edit")
        case "uncaption":
            //: a message's menu, on one's own picture, video or file with a caption: takes the caption away
            //% "Remove caption"
            return qsTrId("rustrx-me-remove-caption")
        case "history":
            //: a message's menu, on an edited message: opens the list of its earlier versions
            //% "Edit history"
            return qsTrId("rustrx-me-edit-history")
        case "endpoll":
            //: a message's menu: ends one's own poll, no more votes count
            //% "End poll"
            return qsTrId("rustrx-me-end-poll")
        case "quote":
            //: a message's menu: puts the message into the text field as a quote
            //% "Quote"
            return qsTrId("rustrx-me-quote")
        case "copy":
            //% "Copy text"
            return qsTrId("rustrx-me-copy")
        case "save": return qsTrId("rustrx-me-save")
        case "more": return qsTrId("rustrx-me-more")
        case "select":
            //% "Select text"
            return qsTrId("rustrx-me-select-text")
        case "selectmany":
            //: a message's menu: choose several messages to forward, delete or copy together
            //% "Select"
            return qsTrId("rustrx-me-select-messages")
        case "link":
            //% "Copy link"
            return qsTrId("rustrx-me-copy-link")
        case "forward":
            //% "Forward"
            return qsTrId("rustrx-me-forward")
        case "emoji":
            if (emote) {
                //: %1 a custom emoji's shortcode
                //% "Add :%1: to my emoji"
                return qsTrId("rustrx-me-add-emote").arg(emote.shortcode || "emoji")
            }
            //: order page: the entries that add a message's custom emoji to one's own
            //% "Add custom emoji"
            return qsTrId("rustrx-la-order-emoji")
        case "makeemoji":
            //: a picture's menu: makes a custom emoji of it (cropped square, named)
            //% "Create emoji from image"
            return qsTrId("rustrx-me-make-emoji")
        case "copypicture":
            //: a picture's menu: the picture onto the clipboard, to paste into another app
            //% "Copy picture"
            return qsTrId("rustrx-me-copy-picture")
        case "source":
            //% "View source"
            return qsTrId("rustrx-me-view-source")
        case "pin":
            return info && info.pinned
                   //% "Unpin"
                   ? qsTrId("rustrx-me-unpin")
                   //% "Pin"
                   : qsTrId("rustrx-me-pin")
        case "report":
            //% "Report"
            return qsTrId("rustrx-me-report")
        case "remove": return qsTrId("rustrx-me-remove")
        }
        return key
    }

    function open(url, props, from) {
        return from ? pageStack.replace(url, props) : pageStack.push(url, props)
    }
    function done(from) { if (from) pageStack.pop() }

    function run(key, info, emote, from) {
        var core = rustrx
        switch (key) {
        case "copy":
            Clipboard.text = info.body
            //% "Text copied"
            Notices.show(qsTrId("rustrx-no-text-copied"), Notice.Short)
            done(from)
            break
        case "select":
            open(Qt.resolvedUrl("../pages/TranscriptPage.qml"), { roomName: info.roomName || "", startId: info.rowId }, from)
            break
        case "selectmany":
            open(Qt.resolvedUrl("../pages/SelectPage.qml"), { roomId: info.roomId, roomName: info.roomName || "", startId: info.eventId }, from)
            break
        case "link":
            Clipboard.text = "https://matrix.to/#/" + encodeURIComponent(info.roomId) + "/" + encodeURIComponent(info.eventId)
            Notices.show(qsTrId("rustrx-no-link-copied"), Notice.Short)
            done(from)
            break
        // into another room or chat of this account: the picker, then a
        // last look, then the notice (the author's ask since 0.4.7)
        case "forward":
            // taken before this page goes: the handler runs after it
            var back = from ? pageStack.previousPage(from) : pageStack.currentPage
            var stack = pageStack, confirmUrl = Qt.resolvedUrl("../pages/ConfirmSendPage.qml")
            var picker = open(Qt.resolvedUrl("../pages/RoomPickerPage.qml"), {
                //% "Forward to"
                title: qsTrId("rustrx-he-forward-to"),
                description: String(info.body || "").split("\n")[0],
                pickSeveral: true
            }, from)
            var media = info.msgType === "image" || info.msgType === "video" || info.msgType === "sticker"
                        || info.msgType === "file" || info.msgType === "audio"
            picker.pickedSeveral.connect(function (rooms) {
                stack.push(confirmUrl, {
                    account: rooms[0].account, roomId: rooms[0].roomId, roomName: rooms[0].name,
                    avatarPath: rooms[0].avatarPath, avatarVersion: rooms[0].avatarVersion, targets: rooms,
                    text: media ? "" : String(info.body || ""),
                    fileName: media && !(info.thumb && (info.msgType === "image" || info.msgType === "sticker"))
                              ? String(info.filename || info.body || "") : "",
                    picture: String(info.thumb || ""),
                    eventId: info.eventId, fromRoom: info.roomId, backTo: back
                })
            })
            picker.picked.connect(function (account, roomId, name, avatarPath, avatarVersion) {
                stack.push(confirmUrl, {
                    account: account, roomId: roomId, roomName: name,
                    avatarPath: avatarPath, avatarVersion: avatarVersion,
                    // a file's or picture's body is its name or caption
                    text: media ? "" : String(info.body || ""),
                    fileName: media && !(info.thumb && (info.msgType === "image" || info.msgType === "sticker"))
                              ? String(info.filename || info.body || "") : "",
                    picture: String(info.thumb || ""),
                    eventId: info.eventId, fromRoom: info.roomId, backTo: back
                })
            })
            break
        // a custom emoji seen in the message, into the user's own pack
        case "emoji":
            core.command({ cmd: "add_user_emote", shortcode: emote.shortcode || "emoji", mxc: emote.mxc })
            done(from)
            break
        // the picture's square as a custom emoji of one's own: the crop,
        // then its name (app.makeEmoji); back to the chat after
        case "copypicture":
            if (core.copyPicture(info.picturePath))
                //% "Picture copied"
                Notices.show(qsTrId("rustrx-no-picture-copied"), Notice.Short)
            else
                //% "This picture cannot be copied"
                Notices.show(qsTrId("rustrx-no-picture-not-copied"), Notice.Short)
            done(from)
            break
        case "makeemoji":
            app.makeEmoji(info.picturePath, from ? pageStack.previousPage(from) : pageStack.currentPage, from)
            break
        case "history":
            core.command({ cmd: "edit_history", room_id: info.roomId, event_id: info.eventId })
            open(Qt.resolvedUrl("../pages/EditHistoryPage.qml"), { eventId: info.eventId }, from)
            break
        case "source":
            core.command({ cmd: "event_source", room_id: info.roomId, event_id: info.eventId })
            open(Qt.resolvedUrl("../pages/SourcePage.qml"), { eventId: info.eventId }, from)
            break
        // one's own poll before anyone voted: its page, filled in, to save
        // as an edit (the rows' Edit of a text or caption is the chat's)
        case "edit":
            if (!info.poll) break
            open(Qt.resolvedUrl("../pages/PollPage.qml"), {
                roomId: info.roomId, roomName: info.roomName || "", editId: info.eventId,
                question: info.poll.question, answerTexts: info.poll.answers,
                multiple: info.poll.multiple, disclosed: info.poll.disclosed
            }, from)
            break
        // the caption taken away (an empty caption edit)
        case "uncaption":
            core.command({ cmd: "edit", room_id: info.roomId, event_id: info.eventId, body: "" })
            done(from)
            break
        // one's own poll: no more votes, an undisclosed one shows its votes
        case "endpoll":
            core.command({ cmd: "poll_end", room_id: info.roomId, event_id: info.eventId })
            done(from)
            break
        // pinned above the chat (for those the room lets)
        case "pin":
            core.command({ cmd: "pin", room_id: info.roomId, event_id: info.eventId, pinned: !info.pinned })
            done(from)
            break
        // with an optional reason: the dialog comes back to the chat
        case "report":
            var room = info.roomId, id = info.eventId
            var d = open(Qt.resolvedUrl("ReasonDialog.qml"), {
                //% "Report this message"
                title: qsTrId("rustrx-he-report-message"),
                acceptText: qsTrId("rustrx-bt-report"),
                text: qsTrId("rustrx-la-report-goes-to-server")
            }, from)
            d.accepted.connect(function () {
                var c = { cmd: "report", room_id: room, event_id: id }
                if (d.reason.trim().length) c.reason = d.reason.trim()
                core.command(c)
            })
            break
        // a moderator removing someone else's message: they see the reason
        // (one's own counts down where it was asked, the row or the page)
        case "remove":
            var r = info.roomId, e = info.eventId
            var rd = open(Qt.resolvedUrl("ReasonDialog.qml"), {
                //% "Remove this message"
                title: qsTrId("rustrx-he-remove-message"),
                acceptText: qsTrId("rustrx-bt-remove"),
                //% "It is removed for everyone; the room sees that a moderator removed it."
                text: qsTrId("rustrx-la-remove-other-note")
            }, from)
            rd.accepted.connect(function () {
                var c = { cmd: "redact", room_id: r, event_id: e }
                if (rd.reason.trim().length) c.reason = rd.reason.trim()
                core.command(c)
            })
            break
        }
    }
}
