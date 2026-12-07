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
import "../poll-history.js" as History

// A room's polls (room info's "Polls"): the open ones, then the ended
// ones, each newest first, with their answers and votes as the chat shows
// them (an undisclosed poll's votes only once it ended). The core's
// poll-only timeline of the room (open_polls, polls.rs); older ones come a
// page at a time when the list is scrolled to its end. A tap goes to the
// poll in the chat, where one votes or ends it.
Page {
    id: page

    property string roomId
    property string roomName

    property var polls: []
    property bool loaded
    property bool loading
    property bool more: true
    // pages asked while the list is not full, as Media and files does
    readonly property int fillPages: 4
    property int filled

    allowedOrientations: Orientation.All

    Component.onCompleted: rustrx.command({ cmd: "open_polls", room_id: roomId })
    Component.onDestruction: rustrx.command({ cmd: "close_polls" })

    Connections {
        target: rustrx
        onRoomPolls: {
            if (list.room_id !== page.roomId) return
            page.polls = History.shelved(list.polls || [])
            page.loading = list.loading === true
            page.more = list.more === true
            page.loaded = true
            fillLater.restart()
        }
    }
    function older() {
        if (!loading && more) rustrx.command({ cmd: "polls_more", room_id: roomId })
    }
    Timer { id: fillLater; interval: 0; onTriggered: page.fill() }
    function fill() {
        if (!loaded || loading || !more) return
        if (view.contentHeight > view.height || filled >= fillPages) return
        filled++
        older()
    }

    function roomPage() {
        return pageStack.find(function (p) { return p.objectName === "room" && p.roomId === page.roomId })
    }
    function open(eventId) {
        var r = roomPage()
        if (!r) return
        r.searchJump = eventId
        r.searchJumpFocused = true
        pageStack.pop(r)
    }

    SilicaListView {
        id: view
        anchors.fill: parent
        model: page.polls

        header: PageHeader {
            //: header of a room's poll history, and the room info line that opens it
            //% "Polls"
            title: qsTrId("rustrx-he-polls")
            description: page.roomName
        }

        delegate: Column {
            width: view.width
            SectionHeader {
                visible: modelData.header === true
                text: !visible ? ""
                      : modelData.section === "ended"
                      //: poll history: the section of polls that have ended
                      //% "Ended"
                      ? qsTrId("rustrx-se-polls-ended")
                      //: poll history: the section of polls still open for votes
                      //% "Open"
                      : qsTrId("rustrx-se-polls-open")
            }
            BackgroundItem {
                id: pollRow
                width: view.width
                height: pollColumn.height + 2 * Theme.paddingMedium
                enabled: !!page.roomPage()
                onClicked: page.open(modelData.event_id)
                readonly property bool countsShown: modelData.disclosed !== false || modelData.ended === true
                readonly property int total: History.total(modelData.answers || [])

                Column {
                    id: pollColumn
                    x: Theme.horizontalPageMargin
                    y: Theme.paddingMedium
                    width: parent.width - 2 * x
                    Label {
                        width: parent.width
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        text: modelData.body || ""
                        color: pollRow.highlighted ? Theme.highlightColor : Theme.primaryColor
                    }
                    Label {
                        width: parent.width
                        truncationMode: TruncationMode.Fade
                        textFormat: Text.PlainText
                        text: (modelData.sender_name || modelData.sender || "") + " · "
                              + Format.formatDate(new Date(modelData.ts || 0), Formatter.DateMedium)
                        font.pixelSize: Theme.fontSizeExtraSmall
                        color: pollRow.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                    }
                    // the answers as the chat's poll shows them, without voting
                    Repeater {
                        model: modelData.answers || []
                        Item {
                            width: pollColumn.width
                            height: Theme.itemSizeExtraSmall
                            Rectangle {
                                anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                                height: parent.height - Theme.paddingSmall
                                visible: pollRow.countsShown
                                width: parent.width * (pollRow.total > 0 ? modelData.count / pollRow.total : 0)
                                radius: Theme.paddingSmall
                                color: Theme.rgba(modelData.mine ? Theme.highlightColor : Theme.primaryColor, Theme.opacityFaint)
                            }
                            Label {
                                anchors { left: parent.left; leftMargin: Theme.paddingSmall; verticalCenter: parent.verticalCenter }
                                width: parent.width - countLabel.width - 2 * Theme.paddingSmall
                                truncationMode: TruncationMode.Fade
                                textFormat: Text.PlainText
                                text: (modelData.mine ? "✓ " : "") + modelData.text
                                color: modelData.mine ? Theme.highlightColor : Theme.primaryColor
                                font.pixelSize: Theme.fontSizeSmall
                            }
                            Label {
                                id: countLabel
                                anchors { right: parent.right; rightMargin: Theme.paddingSmall; verticalCenter: parent.verticalCenter }
                                text: pollRow.countsShown ? modelData.count : ""
                                color: Theme.secondaryColor
                                font.pixelSize: Theme.fontSizeSmall
                            }
                        }
                    }
                }
            }
        }

        footer: Item {
            width: view.width
            height: page.loading || olderButton.visible ? Theme.itemSizeMedium : 0
            BusyIndicator {
                anchors.centerIn: parent
                size: BusyIndicatorSize.Small
                running: page.loading && view.count > 0
            }
            // the pages asked by themselves found too little to scroll:
            // further back only at the reader's ask
            Button {
                id: olderButton
                anchors.centerIn: parent
                visible: page.loaded && !page.loading && page.more && page.filled >= page.fillPages
                         && view.contentHeight <= view.height
                text: qsTrId("rustrx-bt-media-older")
                onClicked: page.older()
            }
        }
        onAtYEndChanged: if (atYEnd && count > 0 && contentHeight > height) page.older()

        ViewPlaceholder {
            enabled: page.loaded && !page.loading && view.count === 0
            //: poll history: no poll found in the room
            //% "No polls"
            text: qsTrId("rustrx-la-polls-none")
            hintText: page.more ? qsTrId("rustrx-la-media-none-recent") : ""
        }
        BusyIndicator {
            anchors.centerIn: parent
            size: BusyIndicatorSize.Large
            running: !page.loaded || page.loading && view.count === 0
        }
        VerticalScrollDecorator { }
    }
}
