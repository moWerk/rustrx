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
import "../components"

// A thread: its root message on top, the replies under it, newest at the
// bottom by the text field; what is sent here goes into the thread.
// Reacting, replying, editing work as in the room.
Page {
    id: page

    property string roomId
    property string roomName
    property string rootId
    // opened from "Reply in thread": the keyboard comes up
    property bool compose

    // the composer lives in the list's header, a scope of its own; it registers here
    property Item composer

    // the room's pictures load by themselves, its links get previews (the
    // settings), as in the room
    property var roomInfo: rustrx.roomInfo(roomId)
    Connections { target: rustrx.rooms; onDataChanged: page.roomInfo = rustrx.roomInfo(page.roomId) }
    Connections { target: rustrx.people; onDataChanged: page.roomInfo = rustrx.roomInfo(page.roomId) }
    readonly property bool mediaLoads: app.mediaLoadsIn(roomInfo)
    readonly property bool linkPreviews: app.linkPreviewsIn(roomInfo)

    Component.onCompleted: {
        rustrx.openThread(roomId, rootId)
        page.roomPage = pageStack.find(function (p) { return p !== page && p.roomId === page.roomId && p.sendHeld !== undefined })
    }
    // the room's page under this one: its identity warnings, and restricted
    // mode's hold on sending (RoomPage.sendHeld), which holds a reply here too
    property Item roomPage: null
    readonly property bool sendHeld: roomPage !== null && roomPage.sendHeld === true
    readonly property var heldFor: {
        if (!sendHeld) return null
        var all = roomPage.identityWarnings
        for (var i = 0; i < all.length; i++)
            if (all[i].state === "pin_violation") return all[i]
        return null
    }
    // what is typed stays as the thread's draft (a back swipe lost it)
    Component.onDestruction: {
        if (composer) composer.saveDraft()
        rustrx.closeThread()
    }

    // a message's Reply, Edit or Save from its More… page, where the row
    // may be gone (MessageActionsPage; the row's own Save shows its spinner)
    function messageAction(key, info) {
        if (key === "save") {
            if (!info.eventId) return
            savingId = info.eventId
            rustrx.exportMedia(info.roomId, info.eventId)
            return
        }
        if (!composer) return
        if (key === "reply") composer.reply(info.eventId, info.sender + ": " + (info.replyBody !== undefined ? info.replyBody : info.body))
        else if (key === "edit") composer.edit(info.eventId, info.editText !== undefined ? info.editText : info.body, info.editShown || "")
        else if (key === "quote") composer.quote(info.sender, info.body)
        else return
        composer.field.forceActiveFocus()
    }
    property string savingId
    Connections {
        target: page.savingId.length ? rustrx : null
        onMediaExported: {
            if (eventId !== page.savingId) return
            page.savingId = ""
            Notices.show(qsTrId("rustrx-no-saved").arg(path))
        }
        onErrorOccurred: if (cmd === "get_media" || cmd === "place_saved") page.savingId = ""
    }

    // what is shown here is read: a threaded read receipt, which the thread
    // lines here and in the other clients go by
    function markSeen() {
        if (status !== PageStatus.Active) return
        var events = 0
        for (var i = 0; i < rustrx.thread.count; i++)
            if (rustrx.thread.get(i).kind === "event") events++
        if (events === 0) return
        rustrx.command({ cmd: "mark_thread_read", "private": !app.sendReceipts })
    }
    onStatusChanged: if (status === PageStatus.Active) markSeen()
    Connections { target: rustrx.thread; onCountChanged: page.markSeen() }

    // the size of Twemoji in the rows' small lines, as in the room
    Binding {
        target: rustrx.thread
        property: "smallEmojiSize"
        value: Math.round(Theme.fontSizeExtraSmall * Tunables.emojiScale)
    }

    // the emoji picker in the keyboard's place, as in the room (EmojiDock)
    function insertEmoji(emoji) {
        if (composer) composer.insert(emoji)
    }
    // the message the picker reacts to, for "React with text"
    property string reactMoreText
    EmojiDock {
        id: emojiDock
        page: page
        // above the list, which is declared after it
        z: 1
        // a pack's picture: a reaction (its address the key), else :shortcode: in the text
        onPickedImage: {
            if (mode === "react")
                rustrx.command({ cmd: "react", room_id: page.roomId, event_id: eventId, key: image.mxc })
            else
                page.insertEmoji(":" + image.shortcode + ":")
        }
        onPicked: {
            if (mode === "react")
                rustrx.command({ cmd: "react", room_id: page.roomId, event_id: eventId, key: emoji })
            else
                page.insertEmoji(emoji)
        }
        onTextReaction: {
            if (!page.composer) return
            page.composer.react(eventId, page.reactMoreText)
            page.composer.field.forceActiveFocus()
        }
    }
    // the PushUpMenu's _contentDeficit fed from the list, as in the room
    // (RoomPage, feedDeficit): its binding was re-entered when a long
    // thread first filled the list
    property bool deficitBusy
    property bool deficitAgain
    function feedDeficit() {
        if (!pushUp.hasOwnProperty("_contentDeficit")) return
        if (deficitBusy) { deficitAgain = true; return }
        deficitBusy = true
        var rounds = 0
        do {
            deficitAgain = false
            pushUp._contentDeficit = Math.max(list.height - (list.contentHeight + pushUp._pdmHeight + pushUp.spacing), 0)
        } while (deficitAgain && ++rounds < 4)
        deficitBusy = false
    }
    SilicaListView {
        id: list
        anchors { top: parent.top; left: parent.left; right: parent.right; bottom: parent.bottom }
        anchors.bottomMargin: emojiDock.aboveKeyboard
        verticalLayoutDirection: ListView.BottomToTop
        model: rustrx.thread
        currentIndex: -1
        onContentHeightChanged: page.feedDeficit()
        Component.onCompleted: page.feedDeficit()
        // the height through a Connections, not the list's onHeightChanged:
        // while the field has focus Silica's VerticalAutoScroll replaces
        // that handler (a PropertyChanges in its active state), so the
        // keyboard's opening fed no deficit, the list slid by the
        // keyboard's height and the field ended at the top (0.9.4 F16)
        Connections { target: list; onHeightChanged: page.feedDeficit() }

        PushUpMenu {
            id: pushUp
            // pictures and videos, each through its gallery picker (videos
            // could not be sent in a thread at all)
            Repeater {
                model: [
                    //% "Send a picture"
                    { videos: false, text: qsTrId("rustrx-me-send-picture") },
                    //% "Send a video"
                    { videos: true, text: qsTrId("rustrx-me-send-video") }
                ]
                MenuItem {
                    text: modelData.text
                    onClicked: {
                        var picker = pageStack.push(modelData.videos ? videoPicker : imagePicker)
                        picker.accepted.connect(function () {
                            for (var i = 0; i < picker.selectedContent.count; i++)
                                rustrx.sendFile(roomId, picker.selectedContent.get(i).filePath, "", rootId)
                        })
                    }
                }
            }
        }

        // the composer, at the bottom of a bottom-to-top list
        header: Column {
            width: list.width
            // a long message wraps to a new line: the field grows downwards,
            // under the keyboard, unless the list follows it
            onHeightChanged: if (page.composer && page.composer.field.activeFocus) list.positionViewAtBeginning()

            Item { width: 1; height: Theme.paddingMedium }

            // restricted mode: why a reply waits, as on the room's page
            Loader {
                width: parent.width
                active: page.heldFor !== null
                sourceComponent: BannerItem {
                    onClicked: pageStack.push(Qt.resolvedUrl("UserPage.qml"),
                                              { userId: page.heldFor.user_id, roomId: page.roomId, name: page.heldFor.name })
                    text: qsTrId("rustrx-la-banner-identity-reset-held").arg(page.heldFor ? page.heldFor.name : "")
                }
            }

            Composer {
                id: composer
                roomId: page.roomId
                rootId: page.rootId
                drafts: true
                // the text stays while restricted mode holds sending
                held: page.sendHeld ? qsTrId("rustrx-no-send-held") : ""
                emojiOpen: emojiDock.open
                timeline: rustrx.thread
                //% "Reply in the thread"
                placeholderText: qsTrId("rustrx-ph-thread")
                Component.onCompleted: {
                    page.composer = composer
                    if (page.compose) field.forceActiveFocus()
                }
                onEmojiClicked: {
                    if (emojiDock.open && emojiDock.mode === "insert")
                        emojiDock.toKeyboard()
                    else
                        emojiDock.show("insert", "")
                }
            }
        }

        delegate: MessageDelegate {
            roomId: page.roomId
            inThread: true
            // a group's sender cues, none in a direct chat
            chatKind: page.roomInfo && page.roomInfo.is_dm === true ? "direct" : "group"
            mediaAutoload: page.mediaLoads
            linkPreviews: page.linkPreviews
            // "+" in the message menu: the picker reacts to this message
            onReactMore: { page.reactMoreText = text; emojiDock.show("react", eventId) }
            onReply: {
                if (!page.composer) return
                page.composer.reply(eventId, text)
                page.composer.field.forceActiveFocus()
            }
            onEdit: {
                if (!page.composer) return
                page.composer.edit(eventId, text, shown)
                page.composer.field.forceActiveFocus()
            }
            onQuoteMessage: {
                if (!page.composer) return
                page.composer.quote(sender, text)
                page.composer.field.forceActiveFocus()
            }
            onMentionSender: {
                if (!page.composer) return
                page.composer.mention(userId, name)
                page.composer.field.forceActiveFocus()
            }
            onResend: rustrx.command({ cmd: "retry_send", room_id: page.roomId, txn_id: txnId })
        }

        // the thread's title over the oldest end
        footer: PageHeader {
            //% "Thread"
            title: qsTrId("rustrx-he-thread")
            description: page.roomName
        }

        // a thread that brings nothing (offline, or it failed) stopped
        // spinning never: the spinner gives up and says so
        BusyIndicator {
            visible: running
            anchors.centerIn: parent
            size: BusyIndicatorSize.Large
            running: list.count === 0 && threadGrace.running
        }
        Timer { id: threadGrace; interval: Tunables.threadLoadMs; running: true }
        ViewPlaceholder {
            enabled: list.count === 0 && !threadGrace.running
            text: rustrx.syncState === "running" || rustrx.syncState === "idle"
                  //% "This thread could not be loaded"
                  ? qsTrId("rustrx-la-thread-not-loaded")
                  : qsTrId("rustrx-la-cover-offline")
        }

        VerticalScrollDecorator { }
    }

    Component {
        id: imagePicker
        MultiImagePickerDialog { }
    }
    Component {
        id: videoPicker
        MultiVideoPickerDialog { }
    }
}
