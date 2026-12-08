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
import "../components"
import "../menu-order.js" as MenuOrder

// A message's entries that are not in its menu, behind "More…" there:
// those below "More…" in the user's order (Settings > App > Chat view,
// menu-order.js) and those the menu had no room for. Above them the message
// as the chat shows it: a MessageDelegate of its own over the chat's model,
// on that one row, that takes no taps. The entries work from a copy of the
// message (MessageDelegate.moreInfo()), not the row: new messages can scroll
// the row away while this page is open. Copying comes back to the chat; the
// source, the text selection and a thread take this page's place; reporting
// and removing count down here first.
Page {
    id: page

    property var info: ({})
    // the entries here, in order (menu-order.js keys)
    property var keys: []
    // the message's row while the list keeps it (null once it is gone)
    property Item row
    // the chat's model and what its page gave the row, for the message shown
    property QtObject timeline
    property bool inThread
    property bool mediaAutoload: true
    property bool linkPreviews
    // the message's row in the model, -1 while it is not there (the model
    // was emptied for another room): then its first line is the header's
    property int modelRow: -1
    function findRow() { modelRow = timeline && page.info.eventId ? timeline.rowOfEvent(page.info.eventId) : -1 }
    Component.onCompleted: findRow()
    Connections {
        target: page.timeline
        onCountChanged: page.findRow()
        onModelReset: page.findRow()
    }

    MessageActions { id: actions }
    RemorsePopup { id: remorse }

    // Reply, Quote, Edit and Save belong to the chat: back there, then done by
    // the chat page (the row may be gone)
    function backToChat(key) {
        var info = page.info, row = page.row, chat = pageStack.previousPage(page)
        pageStack.pop()
        if (key === "save" && row) row.saveMedia()
        else if (chat && chat.messageAction) chat.messageAction(key, info)
    }

    function run(key, emote) {
        var info = page.info
        // a poll's Edit is its page, not the chat's text field
        if (key === "edit" && info.poll) {
            actions.run(key, info, emote, page)
        } else if (key === "reply" || key === "quote" || key === "edit" || key === "save") {
            backToChat(key)
        } else if (key === "thread") {
            pageStack.replace(Qt.resolvedUrl("ThreadPage.qml"),
                              { roomId: info.roomId, roomName: info.roomName, rootId: info.eventId, compose: true })
        } else if (key === "remove" && !info.removeOther) {
            var room = info.roomId, id = info.eventId, core = rustrx
            //% "Removing"
            remorse.execute(qsTrId("rustrx-re-removing"), function () {
                core.command({ cmd: "redact", room_id: room, event_id: id })
                // a remorse runs out at once when its page goes (a back
                // swipe), inside that pop: a second pop there was refused
                // ("Cannot pop while operation is in progress")
                if (page.status === PageStatus.Active) pageStack.pop()
            })
        } else {
            actions.run(key, info, emote, page)
        }
    }

    SilicaFlickable {
        id: flick
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge
        // top-aligned while all of it fits; taller than the page, it opens
        // at its end, every action in view and the message cut at the top,
        // and stays there as the message grows (a picture loading) until
        // the reader moves it (the author, 0.8.8)
        property bool moved
        function pinEnd() { if (!moved) contentY = Math.max(0, contentHeight - height) }
        onMovementStarted: moved = true
        onContentHeightChanged: pinEnd()
        onHeightChanged: pinEnd()

        Column {
            id: column
            width: parent.width

            PageHeader {
                title: page.info.sender || ""
                description: page.modelRow < 0 ? String(page.info.body || "").split("\n")[0] : ""
            }

            // one row of the chat's model; the list shows only it
            Item {
                width: parent.width
                height: shown.height
                visible: page.modelRow >= 0
                ListView {
                    id: shown
                    width: parent.width
                    height: currentItem ? currentItem.height : 0
                    interactive: false
                    clip: true
                    cacheBuffer: 0
                    model: page.modelRow >= 0 ? page.timeline : null
                    currentIndex: page.modelRow
                    highlightRangeMode: ListView.StrictlyEnforceRange
                    preferredHighlightBegin: 0
                    preferredHighlightEnd: height
                    highlightMoveDuration: 0
                    delegate: MessageDelegate {
                        roomId: page.info.roomId || ""
                        roomName: page.info.roomName || ""
                        inThread: page.inThread
                        mediaAutoload: page.mediaAutoload
                        linkPreviews: page.linkPreviews
                    }
                }
                // not tappable here: no menu, reply, link or reaction; a
                // drag still moves the page
                MouseArea { anchors.fill: parent }
            }

            Repeater {
                model: MenuOrder.lines(page.keys, page.info.emotes || [])
                ActionLine {
                    text: actions.text(modelData.key, page.info, modelData.emote)
                    onClicked: page.run(modelData.key, modelData.emote)
                }
            }
        }

        VerticalScrollDecorator {}
    }
}
