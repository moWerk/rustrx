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
import "../effects.js" as Effects
import "../markup.js" as Markup
import "../sender-colours.js" as SenderColours

// The conversation. The list runs bottom to top, so its header, the text
// field, sits at the bottom, and the push-up menu with the attachments
// appears when the newest message is in view.
Page {
    id: page
    // a left room's history is no room to send into (pages look for "room")
    objectName: readOnly ? "left-room" : "room"

    property string roomId
    property string roomName
    // who else is typing here, for the header; their ids in the same
    // order, for each name in its person's colour
    property var typingNames: []
    property var typingIds: []
    // styled text: the names in their colours, the rest escaped
    readonly property string typingDescription: typingNames.length === 1
                                                //: %1 a name
                                                //% "%1 is typing…"
                                                ? Markup.escaped(qsTrId("rustrx-la-typing-one")).arg(typingName(0))
                                                : typingNames.length === 2
                                                //: %1 and %2 names
                                                //% "%1 and %2 are typing…"
                                                ? Markup.escaped(qsTrId("rustrx-la-typing-two")).arg(typingName(0)).arg(typingName(1))
                                                : typingNames.length > 2
                                                //% "Several people are typing…"
                                                ? Markup.escaped(qsTrId("rustrx-la-typing-many"))
                                                : ""
    function typingName(i) { return SenderColours.styledName(typingNames[i], typingIds[i] || "", app.senderColours) }
    property bool paginating
    // the oldest message is in: no more pages to ask for
    property bool atStart
    property bool infoAttached
    // the composer lives in the list header, a scope of its own; it registers here
    property Item composer
    // the timeline is one for the app: this page's room is in it. Not so
    // for a room page under another one (a share opened a second room
    // above it), which neither pages back nor sends receipts until it is
    // in front again and has opened its room anew
    readonly property bool inTimeline: rustrx.openRoomId === roomId
    // a left room's history, opened from Left rooms (LeftRoomsPage): no
    // composer, no message menus, no receipts, no room details
    property bool readOnly
    // the chat shows the history around a date (jumpToDate), not the newest
    // messages: nothing is marked read; newer messages page in at the
    // bottom, and the newest end, a send or the pill bring the live room back
    property bool focused

    Component.onCompleted: {
        // opened from the inbox: its mention, landed on once the room has opened
        if (app.jumpRoom === roomId && app.jumpEvent.length) landOn = app.jumpEvent
        app.jumpRoom = ""
        app.jumpEvent = ""
        rustrx.openRoom(roomId, app.hiddenKinds(roomId))
        if (readOnly) return
        rustrx.command({ cmd: "image_packs", room_id: roomId })
        // the header's trust mark, as Room info's (the core skips big rooms)
        if (roomInfo && roomInfo.encrypted) rustrx.command({ cmd: "room_trust", room_id: roomId })
        // what one may do here (a moderator's Remove, Pin) and the pins
        rustrx.command({ cmd: "room_settings", room_id: roomId })
    }

    // custom emoji and stickers offered here (the user's pack, the enabled
    // ones, the room's), from the core's "image_packs"
    property var packs: []
    readonly property bool hasStickers: {
        for (var i = 0; i < packs.length; i++)
            for (var j = 0; j < packs[i].images.length; j++)
                if (packs[i].images[j].sticker) return true
        return false
    }
    Component.onDestruction: {
        if (composer && !readOnly) composer.saveDraft()
        // the room is left: the unread line goes to where reading stopped
        if (!readOnly) moveLine()
        // the room stays open for its other page in front: the chat
        // attached to a call page goes after the room's own page below the
        // call is back in front
        if (rustrx.openRoomId === roomId && !otherPageOfRoomInFront()) rustrx.closeRoom()
    }
    function otherPageOfRoomInFront() {
        return !!pageStack.find(function (p) {
            return p !== page && p.objectName === page.objectName && p.roomId === page.roomId && p.status === PageStatus.Active
        })
    }

    // the size of Twemoji in the rows' small lines (reactions, a thread's
    // latest reply), which the model renders; once here, not per row
    Binding {
        target: rustrx.timeline
        property: "smallEmojiSize"
        value: Math.round(Theme.fontSizeExtraSmall * Tunables.emojiScale)
    }

    // the chat keeps its place across pages above it (ChatAnchor)
    ChatAnchor {
        id: anchor
        page: page
        list: list
        model: rustrx.timeline
        trace: trace
    }

    onStatusChanged: {
        trace.logStatus()
        anchor.pageStatus(status)
        // a page comes over the chat: the receipt still waiting goes out
        // (the unread line stays until the room is left)
        if (status === PageStatus.Deactivating) {
            sendReceipt()
            stopFx()
        }
        if (status === PageStatus.Active && readOnly) {
            if (!inTimeline) { firstPage = false; rustrx.openRoom(roomId, app.hiddenKinds(roomId)) }
            return
        }
        if (status === PageStatus.Active) {
            app.lastRoom = roomId
            app.lastRoomAccount = rustrx.accountKey
            // back from a room opened above this one: its own messages again
            // (that page closes its room as it goes only while still the open one)
            if (!inTimeline) {
                atStart = false
                paginating = false
                autoPages = 0
                focused = false
                forwarding = false
                firstPage = false
                rustrx.openRoom(roomId, app.hiddenKinds(roomId))
            }
            // opened by Answer on an incoming call: join it
            if (rustrx.takePendingCall() === roomId)
                app.answerCall(roomId)
            readOnArrival()
            // back from a search result: to that message, not to the old place
            if (searchJump.length) {
                var target = searchJump, focused = searchJumpFocused
                searchJump = ""
                searchJumpFocused = false
                anchor.release()
                jumpTo(target, focused)
            }
            // back from Jump to a date (the room's page): to that day
            takeDateJump()
            // the room's page, one swipe to the right; attached once the
            // transition is over (inside it the stack reports a binding loop)
            if (!infoAttached) attachInfo.start()
        }
    }

    Timer {
        id: attachInfo
        interval: 0
        // pushAttached attaches to whatever page is on top: only to this
        // one, in front and still; else at its next return to the front
        onTriggered: {
            if (page.infoAttached || page.status !== PageStatus.Active || pageStack.currentPage !== page) return
            if (pageStack.busy) { attachInfoLater.restart(); return }
            page.infoAttached = true
            pageStack.pushAttached(Qt.resolvedUrl("RoomInfoPage.qml"), { roomId: roomId })
        }
    }
    Timer { id: attachInfoLater; interval: Tunables.retryIntervalMs; onTriggered: attachInfo.start() }

    // a few seconds of patience before an empty room says so while
    // offline; online it says so once the first page of its history is
    // in (the core's "first_page": a room the store has nothing of waits
    // for the sync and the server, which took longer than this)
    Timer { id: openGrace; interval: Tunables.roomOpenGraceMs; running: true }
    // the live location banner's Stop
    RemorsePopup { id: liveRemorse }
    property bool firstPage
    Connections {
        target: rustrx
        onFirstPage: if (roomId === page.roomId) page.firstPage = true
        // no room to open: no first page will come either
        onErrorOccurred: if (cmd === "open_room" && page.inTimeline) page.firstPage = true
    }

    // Reading. The read receipt follows the newest message whose end was
    // on screen, never back: the unread count is what comes after it. The
    // unread line stays put while the room is open, so nothing shifts
    // under the reader, and moves there when the room is left or the app
    // goes to the cover. Nothing is read before the room has opened at its
    // unread line (positioned): marking at the newest end on the first
    // messages marked a room with 30 unread read on opening.
    // ("Mark messages as read only when they have been shown" off: opening
    // the room is enough, the receipt goes to its newest message at once.)

    // the newest message read in this visit (an event id), "" none yet
    property string readUpTo
    // a jump went past unread messages: no receipts until they are in view
    property bool readHeld
    // opened by another app's link (app.showRoom): no receipt until the
    // user's first press or flick on the chat; left untouched, the room
    // stays unread (audit IPC7)
    property bool receiptHeld
    function holdUntilTouch() {
        receiptHeld = true
        markReadTimer.stop()
        markReadTimer.queued = false
    }
    function touched() {
        if (!receiptHeld) return
        receiptHeld = false
        readOnArrival()
    }

    function readingNow() {
        return positioned && !readHeld && !focused && !readOnly && status === PageStatus.Active && inTimeline
                && app.mainActive && rustrx.timeline.count > 0
    }
    // the last read message's row: this visit's receipt, else the unread
    // line's; -1 when neither is known
    function frontierRow() {
        if (!readUpTo.length) return markerRow
        if (frontierCache === -2) frontierCache = rustrx.timeline.rowOfEvent(readUpTo)
        return frontierCache
    }
    // readUpTo's row, looked up once and kept until the rows change: the
    // scroll asked for it on every frame (audit T13); -2 not looked up
    property int frontierCache: -2
    Connections {
        target: rustrx.timeline
        onRowsInserted: page.frontierCache = -2
        onRowsRemoved: page.frontierCache = -2
        onRowsMoved: page.frontierCache = -2
        onModelReset: page.frontierCache = -2
    }
    function frontierInView() {
        var f = frontierRow()
        if (f < 0) return true
        var b = anchor.rowAt(list.contentY + list.height - 1)
        var top = list.indexAt(list.width / 2, list.contentY + Theme.paddingSmall)
        return !!b && f >= b.index && (top < 0 || f <= top)
    }

    // the room opened, its messages changed, back from the cover
    function readOnArrival() {
        if (!positioned || focused || readOnly) return
        if (!app.readWhenShown && !receiptHeld && inTimeline && status === PageStatus.Active)
            queueReceipt("", false)
        readSoon()
    }
    // what is on screen is looked at a moment after the chat moved
    function readSoon() { if (!readScan.running) readScan.start() }
    Timer { id: readScan; interval: Tunables.readScanMs; onTriggered: page.scanRead() }
    function scanRead() {
        if (readHeld && frontierInView()) readHeld = false
        if (receiptHeld || !readingNow()) return
        var bottom = list.contentY + list.height
        var r = anchor.rowAt(bottom - 1)
        if (!r) return
        // its end is below the view: the next older message is the last read
        var row = r.index
        if (r.item && r.item.y + r.item.height > bottom + 1) row++
        var newest = rustrx.timeline.seenEventId(0)
        // the newest message shown: the whole room (own and hidden events too)
        if (row === 0) {
            if (!newest.length || newest !== readUpTo) readTo("")
            return
        }
        var id = rustrx.timeline.seenEventId(row)
        if (!id.length) return
        var f = frontierRow()
        if (f >= 0 && rustrx.timeline.rowOfEvent(id) >= f) return
        readTo(id)
    }
    // id "": the whole room. The unread line goes along only while it is
    // not shown: new messages in a room read to its end bring up no line
    function readTo(id) {
        readUpTo = id.length ? id : rustrx.timeline.seenEventId(0)
        queueReceipt(id, !id.length && rustrx.timeline.rowOfKind("readmarker") < 0)
    }

    // at most one receipt per moment: at the newest end the list's
    // signals can fire every frame (seen: one a frame for five seconds)
    // A whole room's receipt waiting wins over one message's.
    function queueReceipt(id, marker) {
        var waiting = markReadTimer.queued
        if (!waiting || !id.length || markReadTimer.eventId.length) markReadTimer.eventId = id
        markReadTimer.marker = (waiting && markReadTimer.marker) || marker
        markReadTimer.queued = true
        if (!markReadTimer.running) markReadTimer.start()
    }
    Timer {
        id: markReadTimer
        property string eventId
        property bool marker
        property bool queued
        interval: Tunables.markReadMs
        onTriggered: page.sendReceipt()
    }
    // the waiting receipt goes out now; it was queued while the room was
    // in front, so it goes out from the cover too
    function sendReceipt() {
        markReadTimer.stop()
        if (!markReadTimer.queued) return
        markReadTimer.queued = false
        app.markRead(roomId, markReadTimer.marker, markReadTimer.eventId)
    }
    // the unread line to where reading stopped (nothing read in this visit:
    // it stays). One request with the receipt still waiting: two at once
    // for the same message, the second failed with the first.
    function moveLine() {
        markReadTimer.stop()
        var waiting = markReadTimer.queued
        markReadTimer.queued = false
        if (waiting && !markReadTimer.eventId.length) {
            app.markRead(roomId, readUpTo.length > 0 || markReadTimer.marker, "")
            return
        }
        if (!readUpTo.length) return
        var whole = inTimeline && readUpTo === rustrx.timeline.seenEventId(0)
        app.markRead(roomId, true, whole ? "" : readUpTo)
    }
    // back from the cover with this room in front: what is shown now is
    // read (its notification goes with the receipt); off to the cover:
    // the line moves
    Connections {
        target: Qt.application
        onActiveChanged: {
            if (page.status !== PageStatus.Active) return
            if (app.mainActive) page.readOnArrival()
            else page.moveLine()
        }
    }

    // a message is drafted: the push-up menu attaches to it
    readonly property bool hasDraft: !!composer && composer.hasDraft

    // whatever is in the composer, taken out of it (VoicePage calls it too)
    function takeCaption() { return composer ? composer.takeCaption() : "" }
    // the message being replied to, taken out of the composer (VoicePage:
    // a voice message recorded while replying answers it)
    function takeReply() { return composer ? composer.takeReply() : "" }

    function startEdit(eventId, text, shown) {
        if (composer) composer.edit(eventId, text, shown)
        showComposer()
    }

    // a message's Reply, Edit or Save from its More… page, where the row
    // may be gone (MessageActionsPage; the row's own Save shows its spinner)
    function messageAction(key, info) {
        if (key === "reply") {
            if (composer) composer.reply(info.eventId, info.sender + ": " + (info.replyBody !== undefined ? info.replyBody : info.body))
            showComposer()
        } else if (key === "quote") {
            if (composer) composer.quote(info.sender, info.body)
            showComposer()
        } else if (key === "edit") {
            startEdit(info.eventId, info.editText !== undefined ? info.editText : info.body, info.editShown || "")
        } else if (key === "save" && info.eventId) {
            savingId = info.eventId
            rustrx.exportMedia(info.roomId, info.eventId)
        }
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

    // Reply and Edit come from a message's menu: while it was open the list
    // scrolled to keep it in view, and the text field (the list's header, at
    // the bottom) went out of sight. Once the menu has closed, back to the
    // bottom with the field focused.
    function showComposer() { composerLater.restart() }
    Timer {
        id: composerLater
        interval: Tunables.menuCloseMs
        onTriggered: {
            page.viewAtBeginning("composer")
            if (page.composer) page.composer.field.forceActiveFocus()
            trace.log("composer-focused")
        }
    }

    // the composer takes a text reaction; the draft waits meanwhile
    function startTextReaction(eventId, text) {
        if (composer) composer.react(eventId, text)
        showComposer()
    }

    // Scrolling back: the next older page is asked for while the top is
    // still about two screens away, so a fling runs on instead of stopping
    // at the top to wait for it (audit T3); at the top itself as before.
    // The unread seek and the jumps page on their own.
    // Without a finger on the list (at the top as a page lands, the top
    // reached by itself) only a few pages in a row; a touch starts the
    // count again. Only in front with the app active: the list lays out
    // only while the window draws, and its edges are stale until then
    // (audit C1).
    readonly property int scrollPage: 50
    readonly property int autoPageMax: 5
    property int autoPages
    function maybePaginate(atTop) {
        if (paginating || atStart || !inTimeline || list.count === 0) return
        if (!atTop && !(positioned && list.moving && list.contentY - list.originY < 2 * list.height)) return
        if (pageSoon.running) return
        if (!list.moving) {
            if (autoPages >= autoPageMax || status !== PageStatus.Active || !Qt.application.active) return
            ++autoPages
        }
        // who asked for a page: a moving list, by itself, the seek, a jump
        rustrx.perf(list.moving ? "room_page_scroll" : "room_page_auto")
        pageSoon.start()
    }
    // asked for one turn later, never inside the list's own layout that
    // called maybePaginate (atYBeginning, contentY): paginating sets the
    // footer's height, which changes the content height that the
    // PushUpMenu's _contentDeficit and the bottom margin it sets are made
    // of, so the footer's height and _contentDeficit were written again
    // while being written (the two binding loops in the log)
    Timer {
        id: pageSoon
        interval: 0
        onTriggered: {
            if (page.paginating || page.atStart || !page.inTimeline || list.count === 0) return
            page.paginating = true
            rustrx.command({ cmd: "paginate_back", room_id: page.roomId, count: page.scrollPage })
        }
    }
    Timer {
        id: moreLater
        interval: 0
        onTriggered: if (list.atYBeginning) page.maybePaginate(true)
    }

    Connections {
        target: rustrx
        onPaginated: if (roomId === page.roomId) {
            paginating = false
            page.atStart = atStart
            // still at the top: the page brought little to show (state
            // events, hidden ones), so the top never left and loading
            // stopped there until a scroll down and up again; the next
            // page comes by itself
            if (!atStart && list.atYBeginning && page.inTimeline) moreLater.restart()
            // the older page is in the model once the timeline came
            if (page.jumpTarget.length) jumpRetry.restart()
            if (!page.positioned) seekRetry.restart()
        }
        // a failed page (no network while scrolling up): the next scroll tries again
        onErrorOccurred: if (cmd === "paginate_back") {
            paginating = false
            // a left room whose history the server keeps from us
            if (page.readOnly && /403|M_FORBIDDEN/.test(message)) page.historyRefused = true
            // no network while looking for the unread line: open where it is
            if (!page.positioned) { page.seekPages = Tunables.readSeekPages; page.position() }
        }
        onTyping: if (roomId === page.roomId) {
            page.typingIds = userIds
            page.typingNames = names
        }
        onIdentityWarnings: if (roomId === page.roomId) {
            page.identityWarnings = warnings
            // someone's identity changed or was accepted: the mark again
            if (page.roomInfo && page.roomInfo.encrypted && !page.readOnly) rustrx.command({ cmd: "room_trust", room_id: page.roomId })
        }
        onRoomTrust: if (roomId === page.roomId) page.trust = trust
        onImagePacks: if (roomId === page.roomId) page.packs = packs
        // (its notice is the app's, harbour-rustrx.qml: one may come from Settings)
        onEmoteAdded: rustrx.command({ cmd: "image_packs", room_id: page.roomId })
    }

    // the people here whose identity changed ({user_id, name, state}): the
    // first one's warning above the composer, as Element X shows one
    property var identityWarnings: []
    // restricted mode (MSC4153): nothing goes out while a changed identity
    // (not a verified one's: the key strategy refuses that itself) is not
    // accepted on the person's page; the core holds it too (trust.rs)
    readonly property bool sendHeld: {
        if (!rustrx.restrictedMode) return false
        for (var i = 0; i < identityWarnings.length; i++)
            if (identityWarnings[i].state === "pin_violation") return true
        return false
    }

    // the room's picture beside its name in the header, kept current with
    // the room list (a new picture comes with the sync)
    property var roomInfo: rustrx.roomInfo(roomId)
    // how the members' devices stand (room_trust): "unsigned", "verified", ""
    property string trust
    Connections {
        target: rustrx.rooms
        onDataChanged: page.roomInfo = rustrx.roomInfo(page.roomId)
        onCountChanged: page.roomInfo = rustrx.roomInfo(page.roomId)
    }
    Connections {
        target: rustrx.people
        onDataChanged: page.roomInfo = rustrx.roomInfo(page.roomId)
        onCountChanged: page.roomInfo = rustrx.roomInfo(page.roomId)
    }
    // and its name: a new chat opened under the person's ID until the
    // list knew its name (0.9.4 F27), a room renamed while open
    onRoomInfoChanged: if (roomInfo && roomInfo.name && roomInfo.name !== roomName) roomName = roomInfo.name
    readonly property bool hasPicture: !!(roomInfo && roomInfo.avatar_path)
    // the room's pictures load by themselves, its links get previews (the settings)
    readonly property bool mediaLoads: app.mediaLoadsIn(roomInfo)
    readonly property bool linkPreviews: app.linkPreviewsIn(roomInfo)
    // for measuring a bare picture's layer (MessageDelegate.pictureRounding)
    DebugValue { id: debugPictureRounding; name: "debugPictureRounding"; defaultValue: "" }

    // the header stays put; the list runs underneath it. Mirrored (the
    // author, 12-03: we are the right side of the screen, the room speaks
    // to us from the left): the room's picture left-most, the name beside
    // it and the line under the name left-aligned, in every room. Silica's
    // own title and description labels, only anchored at the left instead
    PageHeader {
        id: header
        title: roomName
        // the picture as tall as the name's letters
        readonly property real pictureSize: Math.round(_titleItem.font.pixelSize * Tunables.avatarScale)
        // where the name and the line under it start: after the picture
        readonly property real textStart: Theme.horizontalPageMargin + (page.hasPicture ? pictureSize + Theme.paddingMedium : 0)
        leftMargin: textStart
        // a direct chat's name in the person's colour, so one learns it;
        // a group's keeps Silica's
        readonly property string partnerColour: page.roomInfo && page.roomInfo.is_dm === true ? app.personColour(page.roomInfo.dm_user || "") : ""
        description: page.readOnly
                     //: under a left room's name, its history opened from Left rooms
                     //% "Left room, read only"
                     ? Markup.escaped(qsTrId("rustrx-la-left-room-read-only"))
                     : rustrx.syncState === "idle"
                     ? Markup.escaped(qsTrId("rustrx-la-cover-connecting"))
                     // one word with the cover's for the same state (0.8 audit, T5)
                     : rustrx.syncState !== "running"
                     //% "Offline"
                     ? Markup.escaped(qsTrId("rustrx-la-cover-offline"))
                     // styled: the names in their colours
                     : typingDescription.length && !app.typingIndicatorAboveInput
                     ? typingDescription
                     // a video re-encoded before it goes (Settings, App)
                     : rustrx.shrinkingVideos[page.roomId] === undefined
                     ? ""
                     : rustrx.shrinkingVideos[page.roomId] >= 0
                     //: %1 how much is done, in percent
                     //% "Making the video smaller: %1 %"
                     ? Markup.escaped(qsTrId("rustrx-la-video-shrinking-pct").arg(rustrx.shrinkingVideos[page.roomId]))
                     //% "Making the video smaller…"
                     : Markup.escaped(qsTrId("rustrx-la-video-shrinking"))

        // the room's trust mark at the header's right (Room info's: the
        // warning for a member's unverified device, the check when we
        // verified everyone); the name stops before it
        readonly property real markRoom: trustMark.visible ? trustMark.width + Theme.paddingMedium : 0
        Component.onCompleted: {
            _titleItem.width = Qt.binding(function () {
                return Math.min(_titleItem.implicitWidth, header.width - header.textStart - Theme.horizontalPageMargin - header.markRoom)
            })
            _titleItem.anchors.right = undefined
            _titleItem.anchors.left = header.left
            _titleItem.anchors.leftMargin = Qt.binding(function () { return header.textStart })
        }
        // Silica makes the line under the name when it first has text
        on_DescriptionLabelChanged: if (_descriptionLabel) {
            _descriptionLabel.anchors.right = undefined
            _descriptionLabel.anchors.left = header.left
            _descriptionLabel.anchors.leftMargin = Qt.binding(function () { return header.textStart })
            _descriptionLabel.horizontalAlignment = Text.AlignLeft
            _descriptionLabel.textFormat = Text.StyledText
        }
        Binding {
            target: header._titleItem
            property: "color"
            when: header.partnerColour.length > 0
            value: header.highlighted ? Theme.highlightColor : header.partnerColour
        }

        Image {
            visible: page.hasPicture && status === Image.Ready
            anchors {
                left: parent.left
                leftMargin: Theme.horizontalPageMargin
                verticalCenter: header._titleItem.verticalCenter
            }
            width: header.pictureSize
            height: width
            asynchronous: true
            fillMode: Image.PreserveAspectCrop
            sourceSize.width: width * 2
            sourceSize.height: height * 2
            source: page.hasPicture ? rustrx.picture(page.roomInfo.avatar_path) + "?v=" + (page.roomInfo.avatar_v || 0) : ""
            layer.enabled: app.avatarRadius > 0
            layer.effect: RoundMask { radius: app.avatarRadius }
        }
        // a tap on the header: in a direct chat the person's page (the
        // author, 12-08: the picture under the back indicator cannot take
        // the tap), else the room's info, attached to the right
        MouseArea {
            anchors.fill: parent
            onClicked: {
                var dm = page.roomInfo && page.roomInfo.is_dm === true ? (page.roomInfo.dm_user || "") : ""
                if (dm.length > 0)
                    pageStack.push(Qt.resolvedUrl("UserPage.qml"), { userId: dm, roomId: page.roomId, name: page.roomName })
                else
                    pageStack.navigateForward()
            }
        }
        Icon {
            id: trustMark
            visible: page.trust.length > 0 && page.roomInfo && page.roomInfo.encrypted === true
            anchors {
                right: parent.right
                rightMargin: Theme.horizontalPageMargin
                verticalCenter: header._titleItem.verticalCenter
            }
            width: Theme.iconSizeSmall
            height: width
            sourceSize.width: width
            sourceSize.height: height
            source: page.trust === "unsigned" ? "image://theme/icon-s-high-importance" : "image://theme/icon-m-acknowledge"
            color: page.trust === "unsigned" ? Theme.errorColor : app.okColour
        }
    }

    // The first time the room fills it opens at the unread line. The first
    // messages are the newest few: when the line is further back, older
    // pages come in until it is (a few at most), and nothing is read meanwhile.
    property bool positioned
    property int seekPages
    // the room's unread count as it opened (-1: not taken yet)
    property int openUnread: -1
    readonly property bool seeking: !positioned && list.count > 0
    function position() {
        if (positioned || rustrx.timeline.count === 0) return
        if (openUnread < 0) openUnread = roomInfo ? (roomInfo.unread || 0) : 0
        if (markerRow < 0 && openUnread > 0 && !atStart && seekPages < Tunables.readSeekPages) {
            if (!paginating && inTimeline) {
                ++seekPages
                paginating = true
                rustrx.perf("room_page_seek")
                rustrx.command({ cmd: "paginate_back", room_id: roomId })
            }
            return
        }
        positioned = true
        rustrx.perf("room_positioned")
        if (markerRow === 0) {
            // nothing newer than the last read message: the room opens at its
            // end, the message field in view (centring a message taller than
            // the screen pushed the field out, the author 12-02)
            viewAtBeginning("readmarker newest")
        } else if (markerRow > 0) {
            viewAt("readmarker", markerRow, ListView.Center)
        } else {
            // no line in reach: the newest end, said outright, not left to
            // wherever the seek's pages put the view (Matrix HQ was reported
            // opening at its start, 12-02)
            viewAtBeginning("readmarker not found")
            if (seekPages > 0 && !landOn.length)
                //% "Older unread messages are further back"
                Notices.show(qsTrId("rustrx-no-unread-further-back"), Notice.Short)
        }
        readOnArrival()
        if (landOn.length) {
            var target = landOn
            landOn = ""
            jumpTo(target, true)
        }
    }
    // the read marker's row (-1: none), and the first unread message's row
    // when it is above the view (-1: not): then a pill at the top goes back
    // to it
    property int markerRow: -1
    property int unreadAbove: -1
    // the unread line, else the message our read receipt is on: the unread
    // count runs from the receipt, and the line (m.fully_read, moved by
    // other clients only now and then) can lie further back than any
    // search, which then opened the room at the bottom and read it all
    function findMarker() {
        var line = rustrx.timeline.rowOfKind("readmarker")
        return line >= 0 ? line : rustrx.timeline.rowOwnRead()
    }
    function checkMarker() {
        // read as shown: what comes after the last read message; read on
        // opening: the line
        var f = app.readWhenShown ? frontierRow() : markerRow
        if (f <= 0 || focused || readOnly) { unreadAbove = -1; return }
        // newest first, laid out bottom to top: the row at the view's top
        // edge is the oldest in view
        var top = list.indexAt(list.width / 2, list.contentY + Theme.paddingSmall)
        unreadAbove = top >= 0 && f > top ? f : -1
    }
    onMarkerRowChanged: checkMarker()
    onReadUpToChanged: { frontierCache = -2; checkMarker() }
    Connections {
        target: rustrx.timeline
        onCountChanged: {
            if (trace.enabled) trace.log("count", "n=" + rustrx.timeline.count)
            page.markerRow = page.findMarker()
            page.position()
            page.readOnArrival()
            page.fxScan()
        }
        // a new message decrypted in place: the count stays
        onDataChanged: if (topLeft.row < Effects.scanRows) page.fxScan()
    }

    // Chat effects (effects.js; Settings, App, Chat view): a message that
    // arrives or is sent while the room is shown plays its effect over the
    // page, one at a time; the room as it opened, history and scrolling
    // play none. The newest rows are looked at even while switched off, so
    // switching on never plays what came meanwhile
    property real fxSince: Date.now()
    property var fxChecked: ({})
    property bool fxBaseline: true
    function fxScan() {
        var n = Math.min(rustrx.timeline.count, Effects.scanRows)
        // emptied: the room opens anew (back from a room above, another
        // account), and its rows are a new baseline
        // a date shown (rows paged in at the newest end are old) or a left
        // room read only: nothing plays, and their rows are a new baseline
        if (n === 0 || !inTimeline || focused || readOnly) { fxBaseline = true; return }
        var rows = []
        for (var i = 0; i < n; i++) rows.push(rustrx.timeline.get(i))
        var e = Effects.arrivals(rows, fxSince, fxChecked, fxBaseline)
        fxBaseline = false
        if (Effects.plays(e, app.chatEffects, status === PageStatus.Active && app.mainActive, fxLoader.active)) {
            fxLoader.name = e
            fxLoader.active = true
        }
    }
    Loader {
        id: fxLoader
        property string name
        z: 1000
        anchors.fill: parent
        active: false
        sourceComponent: Component {
            ChatEffect {
                name: fxLoader.name
                onDone: page.stopFx()
            }
        }
    }
    // what plays stops at once and goes a little later, once the render
    // thread has let go of its animators (ChatEffect.halt); the effect goes
    // only after its own signal has returned, too
    function stopFx() {
        if (!fxLoader.active || fxEnd.running) return
        if (fxLoader.item) fxLoader.item.halt()
        fxEnd.start()
    }
    Timer { id: fxEnd; interval: Tunables.effectUnloadMs; onTriggered: fxLoader.active = false }
    // a page over the chat or the app sent away: what plays stops
    Connections {
        target: Qt.application
        onActiveChanged: if (!app.mainActive) page.stopFx()
    }
    // the first unread message is above the view: a pill under the header
    // goes back to it
    BackgroundItem {
        id: unreadPill
        z: 2
        visible: page.unreadAbove >= 0
        anchors { top: header.bottom; horizontalCenter: parent.horizontalCenter }
        width: pillLabel.implicitWidth + 2 * Theme.paddingLarge
        height: pillLabel.implicitHeight + Theme.paddingMedium
        onClicked: if (page.unreadAbove >= 0) page.viewAt("unread pill", page.unreadAbove, ListView.Center)
        Rectangle {
            anchors.fill: parent
            radius: height / 2
            color: Theme.rgba(Theme.highlightBackgroundColor, Theme.opacityHigh)
        }
        Label {
            id: pillLabel
            anchors.centerIn: parent
            font.pixelSize: Theme.fontSizeSmall
            color: Theme.primaryColor
            //: the pill that goes back to the first unread message
            //% "↑ Unread"
            text: qsTrId("rustrx-bt-first-unread")
        }
    }

    // the chat shows a date's messages (jumpToDate): a pill in the unread
    // pill's place goes back to the newest ones
    BackgroundItem {
        id: newestPill
        z: 2
        visible: page.focused
        anchors { top: header.bottom; horizontalCenter: parent.horizontalCenter }
        width: newestLabel.implicitWidth + 2 * Theme.paddingLarge
        height: newestLabel.implicitHeight + Theme.paddingMedium
        onClicked: page.backToLive()
        Rectangle {
            anchors.fill: parent
            radius: height / 2
            color: Theme.rgba(Theme.highlightBackgroundColor, Theme.opacityHigh)
        }
        Label {
            id: newestLabel
            anchors.centerIn: parent
            font.pixelSize: Theme.fontSizeSmall
            color: Theme.primaryColor
            //: the pill that leaves a date's messages for the newest ones
            //% "↓ Newest"
            text: qsTrId("rustrx-bt-back-to-newest")
        }
    }

    // pinned messages: a pill at the right under the header; each tap goes
    // to the next one, the newest first (the chat loads back to it)
    readonly property var pinned: app.roomPinned(roomId)
    property int pinStep
    BackgroundItem {
        id: pinPill
        z: 2
        visible: page.pinned.length > 0
        anchors { top: header.bottom; right: parent.right; rightMargin: Theme.horizontalPageMargin }
        width: pinLabel.implicitWidth + 2 * Theme.paddingLarge
        height: pinLabel.implicitHeight + Theme.paddingMedium
        onClicked: {
            var n = page.pinned.length
            page.jumpTo(page.pinned[n - 1 - (page.pinStep % n)])
            page.pinStep++
        }
        Rectangle {
            anchors.fill: parent
            radius: height / 2
            color: Theme.rgba(Theme.highlightBackgroundColor, Theme.opacityLow)
        }
        Label {
            id: pinLabel
            anchors.centerIn: parent
            font.pixelSize: Theme.fontSizeSmall
            color: Theme.primaryColor
            //: the pill that goes to the room's pinned messages; %n how many
            //% "Pinned (%n)"
            text: qsTrId("rustrx-bt-pinned", page.pinned.length)
        }
    }

    // the chat position trace, off by default (ChatTrace)
    ChatTrace {
        id: trace
        page: page
        list: list
        model: rustrx.timeline
        dock: emojiDock
    }

    // the day of the topmost row while the chat scrolls (DateBadge)
    DateBadge {
        z: 1
        anchors { top: list.top; topMargin: Theme.paddingMedium; horizontalCenter: list.horizontalCenter }
        list: list
        model: rustrx.timeline
    }

    SilicaListView {
        id: list
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        // the emoji picker takes the keyboard's place below the composer (EmojiDock)
        anchors.bottomMargin: emojiDock.aboveKeyboard
        verticalLayoutDirection: ListView.BottomToTop
        model: rustrx.timeline
        // no current item: a message arriving at the newest end moved it, and
        // the view gave it the focus, away from the composer in the header,
        // so the keyboard closed on every message sent or received
        currentIndex: -1
        spacing: Theme.paddingSmall
        clip: true

        onContentYChanged: { trace.logY(); page.checkMarker(); page.readSoon(); page.maybePaginate(false); page.maybeForward() }
        onOriginYChanged: trace.log("oy")
        onContentHeightChanged: { trace.logContentHeight(); page.feedDeficit() }
        onCountChanged: page.feedDeficit()
        onHeightChanged: { trace.log("h"); page.feedDeficit() }
        Component.onCompleted: page.feedDeficit()
        onMovementStarted: { page.autoPages = 0; page.touched(); page.forwardTouched = true }
        onMovementEnded: {
            trace.log("moved")
            page.readSoon()
            page.maybeForward()
        }

        // the oldest end is at the top in this layout: atYBeginning (the
        // ends are where they lie on screen; atYEnd, the newest end, paged
        // at the bottom and with the push-up menu open: a page landing as it
        // closed moved originY before contentHeight, the menu's place jumped
        // and the list flew after it and back, issue #3)
        onAtYBeginningChanged: if (atYBeginning) page.maybePaginate(true)

        // with an empty message an entry sends on its own; with a message
        // drafted it attaches: the text goes along as the caption
        PushUpMenu {
            id: pushUp
            visible: !page.readOnly
            // pictures, videos, files and the location on one page, one step
            // to choose which: videos took the file picker and its folders
            // before (the author's find); three entries keep the thumb's
            // reach short (the author: four is already a long way)
            MenuItem {
                //% "Attach media or a file"
                text: page.hasDraft ? qsTrId("rustrx-me-attach-media-or-file")
                //% "Send media or file"
                                    : qsTrId("rustrx-me-send-media-or-file")
                onClicked: pageStack.push(mediaChoice)
            }
            MenuItem {
                //% "Attach a photo or video"
                text: page.hasDraft ? qsTrId("rustrx-me-attach-photo-or-video")
                //% "Take a photo or video"
                                    : qsTrId("rustrx-me-take-photo-or-video")
                onClicked: {
                    var cam = pageStack.push(Qt.resolvedUrl("CameraPage.qml"))
                    cam.captured.connect(function (path) { rustrx.sendFile(roomId, path, page.takeCaption()) })
                }
            }
            // closest to the edge
            MenuItem {
                //% "Attach a voice message"
                text: page.hasDraft ? qsTrId("rustrx-me-attach-voice")
                //% "Record a voice message"
                                    : qsTrId("rustrx-me-record-voice")
                onClicked: pageStack.push(Qt.resolvedUrl("VoicePage.qml"), { roomId: roomId, takeCaption: page.takeCaption,
                                                                         takeReply: page.takeReply })
            }
        }

        // in a bottom-to-top list the footer is drawn at the top: a line while
        // older messages load (also while the room looks for its unread
        // line), nothing once the beginning is reached; above it the room
        // the messages leave free (chatFiller), so the message field, the
        // header, stays at the bottom while they are few or still loading
        // Its height is written by feedDeficit, not bound: a binding here was
        // re-entered through the list's content height (feedDeficit sets
        // chatFiller from it), a binding loop on every room open
        footer: Item {
            width: list.width
            Component.onCompleted: height = page.footerLine + page.chatFiller
            BusyIndicator {
                visible: running
                anchors.horizontalCenter: parent.horizontalCenter
                y: page.chatFiller + (page.footerLine - height) / 2
                size: BusyIndicatorSize.Small
                running: paginating || page.seeking
            }
        }

        header: Column {
            width: list.width
            // a long message wraps to a new line: the field grows downwards,
            // under the keyboard, unless the list follows it (dodoradio)
            onHeightChanged: {
                trace.log("hdr")
                if (page.composer && page.composer.field.activeFocus) page.viewAtBeginning("grow")
            }

            Item { width: 1; height: Theme.paddingMedium }

            // this room's call (classic or native, app.call) runs while the
            // user reads the chat: back to it (the call page no longer keeps
            // the user away)
            BackgroundItem {
                visible: app.call.state !== "idle" && app.call.state !== "incoming" && app.call.roomId === roomId
                width: parent.width
                height: visible ? Theme.itemSizeSmall : 0
                onClicked: app.showVoip()
                Row {
                    x: Theme.horizontalPageMargin
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.paddingMedium
                    Icon {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "image://theme/icon-m-call"
                        highlighted: parent.parent.highlighted
                    }
                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTrId("rustrx-la-call-return").arg(app.call.peerName || "")
                        color: Theme.highlightColor
                    }
                }
            }

            // a call is running here: join it, or, from the chat attached to
            // this room's open call page, back to it
            BackgroundItem {
                id: callRow
                readonly property bool inIt: !!app.elementCallPage && app.elementCallPage.roomId === roomId
                // not while our own call there shows above (a native one is
                // the room's call too)
                // a call room's call is always there to join (MSC3417)
                readonly property bool callRoom: !!(page.roomInfo && page.roomInfo.call_room)
                visible: (inIt || callRoom || !!(page.roomInfo && page.roomInfo.in_call))
                         && !(app.call.state !== "idle" && app.call.roomId === roomId)
                width: parent.width
                height: visible ? Theme.itemSizeSmall : 0
                // natively (app.nativeIn) it joins the running call, ringing nobody
                onClicked: app.nativeIn(roomId) && !inIt ? app.startNativeCall(roomId, "", true) : app.startElementCall(roomId)
                Row {
                    x: Theme.horizontalPageMargin
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.paddingMedium
                    Icon {
                        anchors.verticalCenter: parent.verticalCenter
                        source: "image://theme/icon-m-call"
                        highlighted: callRow.highlighted
                    }
                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: callRow.inIt
                              //% "In this room's call. Tap to return to it."
                              ? qsTrId("rustrx-la-call-element-return")
                              : callRow.callRoom && !(page.roomInfo && page.roomInfo.in_call)
                              //: a call room's row on its chat page while no call runs there (the tap starts it)
                              //% "Call room, tap to start the call"
                              ? qsTrId("rustrx-la-call-room-start")
                              //% "Call in progress, tap to join"
                              : qsTrId("rustrx-la-call-join")
                        color: Theme.highlightColor
                    }
                }
            }

            // our live location share in this room: until when; a tap stops
            // it after the usual remorse. Also one an earlier run left live
            // (a crash, a kill), which sends nothing any more: its stop
            BackgroundItem {
                id: liveBanner
                readonly property var leftover: app.liveShare.leftoverIn(rustrx.accountKey, roomId)
                visible: app.liveShare.isHere(rustrx.accountKey, roomId) || !!leftover
                width: parent.width
                height: visible ? Math.max(Theme.itemSizeSmall, liveLabel.height + 2 * Theme.paddingMedium) : 0
                onClicked: {
                    var left = leftover
                    //% "Stopping location sharing"
                    liveRemorse.execute(qsTrId("rustrx-la-live-stopping"), function () {
                        if (left) app.liveShare.stopLeftover(left.account, left.room_id)
                        else app.liveShare.stop()
                    })
                }
                Row {
                    x: Theme.horizontalPageMargin
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.paddingMedium
                    // live location's filled pin, coloured as the Icon it replaced
                    LivePin {
                        anchors.verticalCenter: parent.verticalCenter
                        color: liveBanner.highlighted ? Theme.highlightColor : Theme.primaryColor
                    }
                    // wraps as BannerItem does: on a phone's width the tap
                    // hint fell to the fade
                    Label {
                        id: liveLabel
                        anchors.verticalCenter: parent.verticalCenter
                        width: liveBanner.width - 2 * Theme.horizontalPageMargin - Theme.iconSizeMedium - Theme.paddingMedium
                        wrapMode: Text.Wrap
                        maximumLineCount: 3
                        truncationMode: TruncationMode.Fade
                        text: liveBanner.leftover && !app.liveShare.isHere(rustrx.accountKey, roomId)
                              //: room banner: a live location share an earlier run of Rustrx left on (a crash); %1 the time it ends, e.g. 14:30
                              //% "Your live location was left on until %1. Tap to stop."
                              ? qsTrId("rustrx-la-live-banner-left").arg(Format.formatDate(new Date(liveBanner.leftover.until), Formatter.TimeValue))
                              //: %1 the time the share ends, e.g. 14:30
                              //% "Sharing your location until %1. Tap to stop."
                              : qsTrId("rustrx-la-live-banner").arg(Format.formatDate(new Date(app.liveShare.until), Formatter.TimeValue))
                        color: Theme.highlightColor
                    }
                }
            }

            // someone's identity changed (identity_warnings): their page
            // says more and offers what to do
            Loader {
                width: parent.width
                active: page.identityWarnings.length > 0
                sourceComponent: BannerItem {
                    readonly property var warning: page.identityWarnings[0]
                    onClicked: pageStack.push(Qt.resolvedUrl("UserPage.qml"),
                                              { userId: warning.user_id, roomId: page.roomId, name: warning.name })
                    text: warning.state === "verification_violation"
                          //: %1 the person's name in the room
                          //% "%1's verified identity was reset. Tap to review it."
                          ? qsTrId("rustrx-la-banner-identity-reset-verified").arg(warning.name)
                          : !page.sendHeld
                          //: %1 the person's name in the room
                          //% "%1's identity was reset. Tap to review it."
                          ? qsTrId("rustrx-la-banner-identity-reset").arg(warning.name)
                          //: restricted mode: %1 the person's name in the room; their page has Dismiss the warning, which lets the messages go
                          //% "%1's identity was reset. Your messages here wait until you review it. Tap to review it."
                          : qsTrId("rustrx-la-banner-identity-reset-held").arg(warning.name)
                }
            }

            // who is typing, above the field (App > Chat view): only with the
            // switch on, and a whole line high, so it never lies over the
            // newest message (dodoradio, 12-02: off, it was drawn anyway on a
            // line of no height)
            Item {
                width: parent.width
                visible: app.typingIndicatorAboveInput
                height: visible ? typingLine.height + Theme.paddingSmall : 0
                Label {
                    id: typingLine
                    anchors {
                        left: parent.left
                        right: parent.right
                        verticalCenter: parent.verticalCenter
                        leftMargin: Theme.horizontalPageMargin
                        rightMargin: Theme.horizontalPageMargin
                    }
                    opacity: page.typingDescription.length > 0 ? 1 : 0
                    textFormat: Text.StyledText
                    text: page.typingDescription
                    font.pixelSize: Theme.fontSizeExtraSmall
                    color: Theme.secondaryColor
                    horizontalAlignment: Text.AlignLeft
                    elide: Text.ElideRight
                    wrapMode: Text.NoWrap
                }
            }

            Composer {
                id: composer
                visible: !page.readOnly
                roomId: page.roomId
                drafts: true
                offersNewMedia: true
                //: restricted mode: a message not sent while someone's changed identity waits for review (the banner above the field)
                //% "Not sent: review the changed identity in the banner above first."
                held: page.sendHeld ? qsTrId("rustrx-no-send-held") : ""

                typing: true
                packs: page.packs
                emojiOpen: emojiDock.open
                // not another room's, while this page is not the open room
                timeline: page.inTimeline ? rustrx.timeline : null
                //% "Message"
                placeholderText: qsTrId("rustrx-ph-message")
                //: %1 the room's name
                //% "Typing to %1"
                label: app.sendTyping && app.typingHint ? qsTrId("rustrx-la-typing-to").arg(roomName) : ""
                labelVisible: label !== ""
                // no scrolling the chat to the field when it gets its focus
                // back (every return from a page above, and with every step
                // of the keyboard's animation): the chat keeps its place
                autoScroll: false
                Component.onCompleted: if (!page.readOnly) page.composer = composer
                // what was sent is at the newest end
                onMessageSent: page.backToLive()
                // the emoji picker (and the stickers with an empty message);
                // a second tap brings the keyboard back
                onEmojiClicked: {
                    if (emojiDock.open && emojiDock.mode === "insert") {
                        emojiDock.toKeyboard()
                    } else {
                        emojiDock.stickers = page.hasStickers && composer.text.trim().length === 0
                        emojiDock.show("insert", "")
                    }
                }
            }
        }

        delegate: MessageDelegate {
            roomId: page.roomId
            roomName: page.roomName
            // a group's sender cues, none in a direct chat
            chatKind: page.roomInfo && page.roomInfo.is_dm === true ? "direct" : "group"
            mediaAutoload: page.mediaLoads
            linkPreviews: page.linkPreviews
            pictureRounding: debugPictureRounding.value.length ? debugPictureRounding.value : "layer"
            // a row that grows or shrinks (a picture, a menu), for the trace
            property real cpH
            onHeightChanged: {
                trace.logRow(index, cpH, height)
                cpH = height
            }
            onReply: {
                if (page.composer) page.composer.reply(eventId, text)
                page.showComposer()
            }
            onEdit: page.startEdit(eventId, text, shown)
            onQuoteMessage: {
                if (page.composer) page.composer.quote(sender, text)
                page.showComposer()
            }
            // a tap on a sender's name: a mention of them at the cursor
            onMentionSender: {
                if (page.composer) page.composer.mention(userId, name)
                page.showComposer()
            }
            // the failed message goes out again as it was
            onResend: rustrx.command({ cmd: "retry_send", room_id: page.roomId, txn_id: txnId })
            onReactMore: { page.reactMoreText = text; emojiDock.show("react", eventId) }
            onJumpTo: page.jumpTo(eventId)
            readOnly: page.readOnly
            flash: model.event_id !== undefined && model.event_id === page.flashEventId
            onOpenThread: pageStack.push(Qt.resolvedUrl("ThreadPage.qml"),
                                         { roomId: page.roomId, roomName: page.roomName, rootId: eventId, compose: compose })
        }

        ViewPlaceholder {
            id: emptyNote
            readonly property bool online: rustrx.syncState === "running" || rustrx.syncState === "idle"
            enabled: list.count === 0 && (page.firstPage || (!online && !openGrace.running))
            onEnabledChanged: if (enabled) rustrx.perf("room_empty_note")
            // offline the list may be empty for want of a connection, not
            // of messages
            text: page.historyRefused
                  //: a left room's history, opened from Left rooms, that the server does not give
                  //% "The server does not show you this room's history"
                  ? qsTrId("rustrx-la-left-history-refused")
                  : online
                  //% "No messages yet"
                  ? qsTrId("rustrx-la-no-messages")
                  : qsTrId("rustrx-la-cover-offline")
        }

        // an empty room's first messages on their way (the unread seek
        // shows at the top, in the footer)
        BusyIndicator {
            visible: running
            anchors.centerIn: parent
            size: BusyIndicatorSize.Large
            running: list.count === 0 && !emptyNote.enabled
        }

        VerticalScrollDecorator { }
    }
    // the first press on the chat while the receipt is held (receiptHeld):
    // noted, and passed on to the list and its rows
    MouseArea {
        anchors.fill: list
        enabled: page.receiptHeld
        onPressed: { mouse.accepted = false; page.touched() }
    }

    Component {
        id: multiImagePicker
        MultiImagePickerDialog { }
    }
    Component {
        id: multiVideoPicker
        MultiVideoPickerDialog { }
    }
    // the gallery picker for pictures or the one for videos, in this page's
    // place; what was chosen is sent, the composer's text the caption of a
    // single one
    // spoiler: covered for the others until tapped (the media page's switch)
    // gallery: several chosen go as one gallery message (MSC4274), the
    // composer's text its caption (the media page's switch)
    function pickMedia(videos, spoiler, gallery) {
        var picker = pageStack.replace(videos ? multiVideoPicker : multiImagePicker)
        picker.accepted.connect(function () {
            var n = picker.selectedContent.count
            if (gallery === true && n > 1) {
                var paths = []
                for (var j = 0; j < n; j++) paths.push(picker.selectedContent.get(j).filePath)
                rustrx.sendGallery(roomId, paths, page.takeCaption(), "", spoiler === true)
                return
            }
            var caption = n === 1 ? page.takeCaption() : ""
            for (var i = 0; i < n; i++)
                rustrx.sendFile(roomId, picker.selectedContent.get(i).filePath, caption, "", spoiler === true)
        })
    }
    // the file picker in this page's place, several files at once as the
    // gallery pickers; what was chosen is sent, the composer's text the
    // caption of a single one.
    // Accept in a folder goes straight back to the chat (the picker's
    // accept destination; its own default went up one folder per Accept,
    // and each Accept sent the files again: C2 12-06), and they are sent
    // once whatever happens
    function pickFile() {
        var picker = pageStack.replace(filePicker, { _maskedAcceptDestination: page,
                                                     acceptDestinationAction: PageStackAction.Pop })
        var sent = false
        picker.accepted.connect(function () {
            if (sent) return
            sent = true
            var caption = picker.selectedContent.count === 1 ? page.takeCaption() : ""
            for (var i = 0; i < picker.selectedContent.count; i++)
                rustrx.sendFile(roomId, picker.selectedContent.get(i).filePath, caption)
        })
    }
    Component {
        id: mediaChoice
        Page {
            Column {
                width: parent.width
                PageHeader {
                    title: page.hasDraft ? qsTrId("rustrx-me-attach-media-or-file") : qsTrId("rustrx-me-send-media-or-file")
                }
                Repeater {
                    model: [
                        //% "Pictures"
                        { videos: false, text: qsTrId("rustrx-la-media-pictures"), icon: "image://theme/icon-m-image" },
                        //% "Videos"
                        { videos: true, text: qsTrId("rustrx-la-media-videos"), icon: "image://theme/icon-m-video" },
                        //: the attachment choice: any file, through the file picker
                        //% "Files"
                        { file: true, text: qsTrId("rustrx-la-media-files"), icon: "image://theme/icon-m-document" },
                        //: the attachment choice: send where you are now
                        //% "Location"
                        { location: true, text: qsTrId("rustrx-la-media-location"), icon: "image://theme/icon-m-location" },
                        //: the attachment choice: share where you are for a while (live location)
                        //% "Live location"
                        { live: true, text: qsTrId("rustrx-la-media-live-location"), icon: "" }
                    ]
                    BackgroundItem {
                        id: choiceRow
                        width: parent.width
                        height: Theme.itemSizeMedium
                        onClicked: modelData.live ? pageStack.replace(Qt.resolvedUrl("LiveLocationPage.qml"), { roomId: page.roomId })
                                   : modelData.location ? pageStack.replace(Qt.resolvedUrl("LocationPage.qml"), { roomId: page.roomId })
                                   : modelData.file ? page.pickFile()
                                   : page.pickMedia(modelData.videos, spoilerSwitch.checked, gallerySwitch.checked)
                        Icon {
                            id: choiceIcon
                            x: Theme.horizontalPageMargin
                            anchors.verticalCenter: parent.verticalCenter
                            // live location's filled pin takes the place (and size) of the icon
                            width: modelData.live ? Theme.iconSizeMedium : implicitWidth
                            source: modelData.icon
                            highlighted: choiceRow.highlighted
                        }
                        LivePin {
                            visible: !!modelData.live
                            anchors.centerIn: choiceIcon
                            color: choiceRow.highlighted ? Theme.highlightColor : Theme.primaryColor
                        }
                        Label {
                            anchors { left: choiceIcon.right; leftMargin: Theme.paddingLarge; verticalCenter: parent.verticalCenter }
                            text: modelData.text
                            color: choiceRow.highlighted ? Theme.highlightColor : Theme.primaryColor
                        }
                    }
                }
                // the pictures or videos chosen next go out covered: the
                // others see them once they tap (MSC4193, as Cinny)
                TextSwitch {
                    id: spoilerSwitch
                    //: the attachment page: the pictures or videos chosen next are covered until tapped
                    //% "Send as spoiler"
                    text: qsTrId("rustrx-sw-media-spoiler")
                    //: under Send as spoiler
                    //% "Pictures and videos only. Others see them once they tap."
                    description: qsTrId("rustrx-la-media-spoiler-hint")
                }
                // several pictures or videos chosen next go as one message
                // (MSC4274, Element X's gallery); off: one message each
                TextSwitch {
                    id: gallerySwitch
                    //: the attachment page: several pictures or videos chosen next go as one gallery message
                    //% "Send as one gallery"
                    text: qsTrId("rustrx-sw-media-gallery")
                    //: under Send as one gallery
                    //% "Several pictures or videos in one message. Some apps show only its text."
                    description: qsTrId("rustrx-la-media-gallery-hint")
                }
            }
        }
    }

    Component {
        id: filePicker
        MultiFilePickerDialog { }
    }

    function insertEmoji(emoji) {
        if (composer) composer.insert(emoji)
    }
    // the message the picker reacts to, for "React with text"
    property string reactMoreText
    // the emoji picker in the keyboard's place (EmojiDock)
    EmojiDock {
        id: emojiDock
        page: page
        trace: trace
        packs: page.packs
        // a pack's picture: a reaction (its address the key), a sticker sent
        // (an empty message, and the image is one), else :shortcode: in the text
        onPickedImage: {
            if (mode === "react")
                rustrx.command({ cmd: "react", room_id: page.roomId, event_id: eventId, key: image.mxc })
            else if (stickers && image.sticker && (!page.composer || page.composer.text.trim().length === 0)) {
                rustrx.command({ cmd: "send_sticker", room_id: page.roomId, mxc: image.mxc,
                                 body: image.body || image.shortcode, info: image.info })
                emojiDock.open = false
            } else
                page.insertEmoji(":" + image.shortcode + ":")
        }
        onTextReaction: page.startTextReaction(eventId, page.reactMoreText)
        onPicked: {
            if (mode === "react")
                rustrx.command({ cmd: "react", room_id: page.roomId, event_id: eventId, key: emoji })
            else
                page.insertEmoji(emoji)
        }
    }

    // A reply's quote tapped: the chat goes to the message it answers. Not
    // loaded yet, older pages come in until it is (a few at most), then it
    // shows in the middle with a moment of highlight.
    property string jumpTarget
    property int jumpPages
    property string flashEventId
    // An inbox mention to land on (app.showEvent): once the room has
    // positioned, a jump as a reply's; beyond the pages a jump goes back,
    // the history around it, focused, as a date's (openFocusedAt)
    property string landOn
    property bool jumpFocusing
    function jumpTo(eventId, focusing) {
        jumpTarget = eventId
        jumpPages = 0
        jumpFocusing = focusing === true
        tryJump()
    }
    function tryJump() {
        if (!jumpTarget.length) return
        var row = rustrx.timeline.rowOfEvent(jumpTarget)
        if (row >= 0) {
            // past unread messages (a newer pinned one): they are not read
            // until they were in view
            var f = frontierRow()
            if (f >= 0 && row < f) readHeld = true
            viewAt("jump", row, ListView.Center)
            flashEventId = jumpTarget
            flashOff.restart()
            jumpTarget = ""
            return
        }
        if (jumpFocusing && !focused && !atStart && jumpPages >= Tunables.jumpMaxPages) {
            var far = jumpTarget
            jumpTarget = ""
            openFocusedAt(far)
            return
        }
        if (atStart || jumpPages >= Tunables.jumpMaxPages) {
            jumpTarget = ""
            //% "The original message is too far back"
            Notices.show(qsTrId("rustrx-no-jump-too-far"), Notice.Short)
            return
        }
        if (!paginating && page.inTimeline) {
            ++jumpPages
            paginating = true
            rustrx.perf("room_page_jump")
            rustrx.command({ cmd: "paginate_back", room_id: roomId })
        }
    }
    Timer { id: jumpRetry; interval: Tunables.menuCloseMs; onTriggered: page.tryJump() }

    // Search in the room (RoomSearchPage, over the room's page): the
    // message to jump to once this page is in front again
    property string searchJump
    // the poll history's jump: beyond the pages it goes back, focused, as
    // an inbox mention's (a poll may be far back)
    property bool searchJumpFocused
    Timer { id: seekRetry; interval: Tunables.menuCloseMs; onTriggered: page.position() }

    // A left room's history the server does not give (LeftRoomsPage)
    property bool historyRefused

    // Jump to a date (the room's page, DatePickerDialog): the day's first
    // message, shown in the middle with the jump's highlight. Where the
    // loaded messages reach back past that day it is among them; else the
    // server names the day's first event (event_at_time) and the chat
    // shows the history around it (focused) until the newest end, a send
    // or the pill brings the live room back.
    property real dateJump
    // the picker's answer may come before or after this page is in front
    onDateJumpChanged: if (status === PageStatus.Active) takeDateJump()
    function takeDateJump() {
        if (dateJump <= 0) return
        var day = dateJump
        dateJump = 0
        anchor.release()
        jumpToDate(day)
    }
    // the day being looked for: its start and the next day's (local ms)
    property real dateAsked
    property real dateEnd
    // the focused rows are on their way (openRoomAt)
    property bool focusWaiting
    function jumpToDate(dayStart) {
        var d = new Date(dayStart)
        dateAsked = dayStart
        dateEnd = new Date(d.getFullYear(), d.getMonth(), d.getDate() + 1).getTime()
        var at = rustrx.timeline.rowAtTime(dayStart)
        // a date's history ends before the newest messages: none after the
        // day in it says nothing
        if ((at.covered || atStart) && (at.row >= 0 || !focused)) {
            landOnDate(at.row)
            return
        }
        rustrx.command({ cmd: "event_at_time", room_id: roomId, ts: dayStart })
    }
    function landOnDate(row) {
        var end = dateEnd
        dateAsked = 0
        if (row < 0) {
            //% "No messages on or after that date"
            Notices.show(qsTrId("rustrx-no-date-nothing-after"), Notice.Short)
            return
        }
        var item = rustrx.timeline.get(row)
        if (item.ts >= end)
            //% "Nothing was written that day. This is the next message."
            Notices.show(qsTrId("rustrx-no-date-next-message"), Notice.Short)
        jumpTo(item.event_id)
    }
    Connections {
        target: rustrx
        onEventAtTime: {
            if (answer.room_id !== page.roomId || answer.asked !== page.dateAsked) return
            if (!answer.found) {
                page.dateAsked = 0
                if (answer.reason === "unsupported")
                    //% "Your server cannot look up dates in a chat"
                    Notices.show(qsTrId("rustrx-no-date-unsupported"), Notice.Long)
                else
                    Notices.show(qsTrId("rustrx-no-date-nothing-after"), Notice.Short)
                return
            }
            // loaded after all (a page came meanwhile)
            if (rustrx.timeline.rowOfEvent(answer.event_id) >= 0) {
                page.landOnDate(rustrx.timeline.rowAtTime(page.dateAsked).row)
                return
            }
            page.openFocusedAt(answer.event_id)
        }
        onErrorOccurred: {
            if (cmd === "event_at_time") page.dateAsked = 0
            // the history there could not be had: the newest messages again
            if (cmd === "open_room" && page.focusWaiting) {
                page.focusWaiting = false
                page.dateAsked = 0
                page.backToLive()
            }
            if (cmd === "paginate_forward") page.forwarding = false
        }
        onPaginatedForward: if (roomId === page.roomId) {
            page.forwarding = false
            if (atEnd) page.backToLive(true)
            else if (list.atYEnd) forwardLater.restart()
        }
    }
    // the history around an event: nothing is read in the old messages,
    // what was waiting goes now
    function openFocusedAt(eventId) {
        sendReceipt()
        focused = true
        focusWaiting = true
        focusTarget = eventId
        forwardTouched = false
        focusGiveUp.restart()
        atStart = false
        paginating = false
        forwarding = false
        openGrace.restart()
        firstPage = false
        rustrx.openRoomAt(roomId, eventId, app.hiddenKinds(roomId))
    }
    // the focused rows came: to the day's first message (or the inbox's
    // mention). Known by the event asked for, or by rows reaching back past
    // the day (the event itself may be one the chat hides); a late full
    // list of the live timeline is neither
    property string focusTarget
    function landFocused() {
        page.focusWaiting = false
        focusGiveUp.stop()
        if (page.dateAsked > 0) page.landOnDate(rustrx.timeline.rowAtTime(page.dateAsked).row)
        else page.jumpTo(page.focusTarget)
    }
    Connections {
        target: rustrx.timeline
        onCountChanged: if (page.focusWaiting && rustrx.timeline.count > 0
                            && (rustrx.timeline.rowOfEvent(page.focusTarget) >= 0
                                || (page.dateAsked > 0 && rustrx.timeline.rowAtTime(page.dateAsked).covered)))
            page.landFocused()
    }
    // neither ever came (the room's start, the event hidden): what is there
    Timer {
        id: focusGiveUp
        interval: Tunables.roomOpenGraceMs
        onTriggered: if (page.focusWaiting && rustrx.timeline.count > 0) page.landFocused()
    }

    // newer messages of a date's history, at the newest end
    property bool forwarding
    // only after the reader moved the chat: the landing itself may lie at
    // the newest end of what came, and the live room would take its place
    property bool forwardTouched
    function maybeForward() {
        if (!focused || focusWaiting || forwarding || !forwardTouched || !inTimeline || list.count === 0 || !list.atYEnd) return
        forwarding = true
        rustrx.command({ cmd: "paginate_forward", room_id: roomId, count: scrollPage })
    }
    Timer { id: forwardLater; interval: 0; onTriggered: page.maybeForward() }
    // the live room again: the newest messages, in view (not when the
    // newest end was reached by scrolling: the view is there already)
    function backToLive(atEnd) {
        if (!focused) return
        focused = false
        focusWaiting = false
        forwarding = false
        atStart = false
        paginating = false
        firstPage = false
        rustrx.openRoom(roomId, app.hiddenKinds(roomId))
        if (atEnd !== true) viewAtBeginning("live")
    }
    Timer { id: flashOff; interval: Tunables.jumpFlashMs * 3; onTriggered: page.flashEventId = "" }

    // Silica's PushUpMenu binds _contentDeficit to the list's content height
    // and writes it into the list's bottomMargin; when a room's first rows
    // fill the list, that write lays the list out again, the content height
    // changes inside it and the binding was re-entered (the binding loop on
    // every room open). Same formula, fed from the list instead: a change
    // arriving during the write is applied right after it.
    // The deficit as bottom margin puts short content at the list's top, in
    // this bottom-to-top list the message field too (under the page's header
    // while a room's first rows load, the author's find, 12-02): the free
    // room goes into the footer instead (chatFiller, at the top), out of the
    // content height without it, so the field stays at the bottom and the
    // deficit is 0 whenever the filler takes it.
    property bool deficitBusy
    property bool deficitAgain
    readonly property real footerLine: paginating || page.seeking ? Theme.itemSizeSmall : Theme.paddingLarge
    onFooterLineChanged: feedDeficit()
    property real chatFiller
    // the footer's height: its line and the filler (written, not bound: footer above)
    function fitFooter() {
        var f = list.footerItem
        if (f && f.height !== footerLine + chatFiller) f.height = footerLine + chatFiller
    }
    function feedDeficit() {
        if (!pushUp.hasOwnProperty("_contentDeficit")) { fitFooter(); return }
        if (deficitBusy) { deficitAgain = true; return }
        deficitBusy = true
        var rounds = 0
        do {
            deficitAgain = false
            // no pull-down menu here and the menu's spacing is 0: the two terms stay fixed
            var free = list.height - pushUp._pdmHeight - pushUp.spacing
            // the content without the filler: the footer counts with its
            // line as it is now, whatever height it still has
            var natural = list.contentHeight - (list.footerItem ? list.footerItem.height : 0) + footerLine
            // with no rows (a room's first open) the list lays the field
            // out below its content's end (Qt 5.6's empty bottom-to-top
            // extents): that much less filler and no deficit leave the list
            // one place only, the field at the bottom, and the push-up menu
            // below it, not over it (C2, 12-03)
            var header = list.count === 0 && list.headerItem ? list.headerItem.height : 0
            var filler = Math.max(free - natural - header, 0)
            if (filler !== chatFiller) chatFiller = filler
            // a change of the content height this causes comes back as deficitAgain
            fitFooter()
            pushUp._contentDeficit = Math.max(free - (natural + filler + header), 0)
        } while (deficitAgain && ++rounds < 4)
        deficitBusy = false
    }

    // positioning, with a trace line before and after
    function viewAt(tag, index, mode) {
        trace.log("pos<" + tag, "i=" + index)
        list.positionViewAtIndex(index, mode)
        trace.log("pos>" + tag)
    }
    function viewAtBeginning(tag) {
        trace.log("pos<" + tag, "beginning")
        list.positionViewAtBeginning()
        trace.log("pos>" + tag)
    }
}
