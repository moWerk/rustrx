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
import "../selection.js" as Selection
import "../transcript.js" as Transcript

// Several messages at once (a message's menu, "Select"): the chat again,
// each message a tap to choose, with a check mark; then Forward (into one
// room, through the room picker and the last look), Delete (one's own) or
// Copy text. A page of its own over the chat, so Back leaves the choice
// (Silica's back swipe cannot be held on the chat's own page).
Page {
    id: page

    property string roomId
    property string roomName
    // the message the menu was opened on: chosen, and in view
    property string startId

    // event id -> the row as chosen (selection.js reads it)
    property var picked: ({})
    property int count
    readonly property var chosen: {
        count   // re-read when the choice changes
        var out = []
        for (var id in picked) out.push(picked[id])
        return out
    }
    readonly property var can: Selection.allowed(chosen)

    function toggle(row) {
        var p = picked
        if (p[row.event_id]) delete p[row.event_id]
        else p[row.event_id] = row
        picked = p
        count = Object.keys(p).length
    }
    // the chosen ids, oldest first
    function ids() {
        return Selection.ordered(Object.keys(picked), function (id) { return rustrx.timeline.rowOfEvent(id) })
    }

    Component.onCompleted: {
        var row = rustrx.timeline.rowOfEvent(startId)
        if (row < 0) return
        var m = rustrx.timeline.get(row)
        if (Selection.selectable(m)) toggle(m)
        startRow = row
        placeStart.start()
    }
    // once the list has laid out its rows (Qt 5.6 has no callLater)
    property int startRow: -1
    Timer {
        id: placeStart
        interval: 0
        onTriggered: if (page.startRow >= 0) list.positionViewAtIndex(page.startRow, ListView.Center)
    }

    function forward() {
        var order = ids()
        if (!order.length) return
        var items = order.map(function (id) { return picked[id] })
        var back = pageStack.previousPage(page)
        var stack = pageStack, confirmUrl = Qt.resolvedUrl("ConfirmSendPage.qml"), from = page.roomId
        var picker = pageStack.push(Qt.resolvedUrl("RoomPickerPage.qml"), {
            title: qsTrId("rustrx-he-forward-to"),
            //: the room picker's line under "Forward to": %n messages chosen
            //% "%n messages"
            description: qsTrId("rustrx-la-forward-count", order.length),
            pickSeveral: true
        })
        picker.pickedSeveral.connect(function (rooms) {
            stack.push(confirmUrl, {
                account: rooms[0].account, roomId: rooms[0].roomId, roomName: rooms[0].name,
                avatarPath: rooms[0].avatarPath, avatarVersion: rooms[0].avatarVersion, targets: rooms,
                text: Transcript.build(items).text,
                eventIds: order, fromRoom: from, backTo: back
            })
        })
        picker.picked.connect(function (account, roomId, name, avatarPath, avatarVersion) {
            stack.push(confirmUrl, {
                account: account, roomId: roomId, roomName: name,
                avatarPath: avatarPath, avatarVersion: avatarVersion,
                text: Transcript.build(items).text,
                eventIds: order, fromRoom: from, backTo: back
            })
        })
    }
    function remove() {
        var order = ids(), room = page.roomId, core = rustrx
        if (!order.length) return
        //: %n of one's own messages being removed (a remorse timer)
        //% "Removing %n messages"
        remorse.execute(qsTrId("rustrx-re-removing-several", order.length), function () {
            for (var i = 0; i < order.length; i++)
                core.command({ cmd: "redact", room_id: room, event_id: order[i] })
            // run out early as the page goes: it is going already (MessageActionsPage)
            if (page.status === PageStatus.Active) pageStack.pop()
        })
    }
    function copy() {
        var order = ids()
        Clipboard.text = Transcript.build(order.map(function (id) { return page.picked[id] })).text
        //: %n messages copied as text
        //% "%n messages copied"
        Notices.show(qsTrId("rustrx-no-messages-copied", order.length), Notice.Short)
        pageStack.pop()
    }

    // here: Back during it keeps the messages
    RemorsePopup { id: remorse }

    PageHeader {
        id: header
        //: the select page's title: %n messages chosen
        //% "%n selected"
        title: qsTrId("rustrx-he-selected", page.count)
        description: page.roomName
    }

    SilicaListView {
        id: list
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: bar.top }
        clip: true
        verticalLayoutDirection: ListView.BottomToTop
        model: rustrx.timeline
        currentIndex: -1

        delegate: MessageDelegate {
            roomId: page.roomId
            roomName: page.roomName
            selecting: true
            selected: page.count >= 0 && !!page.picked[model.event_id || ""]
            onToggleSelected: page.toggle(rustrx.timeline.get(index))
        }

        VerticalScrollDecorator { }
    }

    // what the choice allows; a choice that allows it lights the button
    Row {
        id: bar
        anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter }
        height: Theme.itemSizeLarge
        spacing: Theme.paddingLarge * 2
        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            icon.source: "image://theme/icon-m-forward"
            enabled: page.can.forward
            onClicked: page.forward()
        }
        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            icon.source: "image://theme/icon-m-delete"
            enabled: page.can.remove
            onClicked: page.remove()
        }
        IconButton {
            anchors.verticalCenter: parent.verticalCenter
            icon.source: "image://theme/icon-m-clipboard"
            enabled: page.can.copy
            onClicked: page.copy()
        }
    }
}
