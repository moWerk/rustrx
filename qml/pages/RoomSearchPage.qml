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
import "../components"
import "../markup.js" as Markup
import "../search-all.js" as SearchAll
import "../sender-colours.js" as SenderColours

// Search in the room, as nheko does it: the loaded messages filtered by
// text, sender name or user ID (TimelineModel::search), so encrypted rooms
// are searched too. "Search older messages" pages back through the room's
// page (searchOlder), a bounded number of pages, with a stop; the results
// follow as they come. A tap goes back to the chat at that message, the
// same jump as a reply's quote. "Only mentions of you" (nheko's filter)
// keeps the messages that mention you, all of them while nothing is typed.
Page {
    id: page

    property string roomId
    property string roomName
    // what is typed
    property string typed
    property var results: []
    // only the messages that mention the user (searchMentions)
    property bool mentionsOnly
    // something to list: a text typed, or the mentions
    readonly property bool asking: typed.trim().length > 0 || mentionsOnly
    onMentionsOnlyChanged: refresh()
    // paging back: on, and the pages loaded in this run
    property bool running
    property int pagesDone

    // the room's page under the room's own page, for its pages and the jump
    function roomPage() {
        return pageStack.find(function (p) { return p.objectName === "room" && p.roomId === page.roomId })
    }
    readonly property bool atStart: { var r = roomPage(); return !!r && r.atStart }

    function refresh() {
        if (rustrx.openRoomId !== roomId) { results = []; return }
        results = mentionsOnly ? rustrx.timeline.searchMentions(typed, Tunables.searchMaxResults)
                               : rustrx.timeline.search(typed, Tunables.searchMaxResults)
    }
    onTypedChanged: debounce.restart()
    Component.onCompleted: if (typed.length) debounce.restart()
    Timer { id: debounce; interval: Tunables.searchDebounceMs; onTriggered: page.refresh() }
    Connections { target: rustrx.timeline; onCountChanged: if (page.asking) debounce.restart() }

    function start() {
        pagesDone = 0
        running = true
        step()
    }
    function stop() { running = false }
    function step() {
        var r = roomPage()
        if (!running || !r) { running = false; return }
        if (r.atStart) { running = false; return }
        // a page already on its way (the chat's own): its answer goes on
        r.searchOlder()
    }
    // the next page one turn later: the room's page clears its paginating
    // in its own handler of the same signal
    Timer { id: nextStep; interval: 0; onTriggered: page.step() }
    Connections {
        target: rustrx
        onPaginated: {
            if (!page.running || roomId !== page.roomId) return
            ++page.pagesDone
            if (atStart || page.pagesDone >= Tunables.searchMaxPages) page.running = false
            else nextStep.restart()
        }
        onErrorOccurred: if (cmd === "paginate_back") page.running = false
    }
    Component.onDestruction: running = false

    function open(eventId) {
        var r = roomPage()
        if (!r) return
        r.searchJump = eventId
        pageStack.pop(r)
    }

    // what is lit in a result: the typed text as one piece, as it is matched
    readonly property var litWords: typed.trim().length ? [typed.trim().toLowerCase().replace(/\s+/g, " ")] : []

    // the title and the field above the list, not in its header: each
    // letter makes a new list, and a list is a focus scope that gave the
    // focus away from its header after one letter (0.8.6, the author's
    // find; MembersPage, SearchPage)
    Column {
        id: top
        width: parent.width
        PageHeader {
            //: header of the page that searches this room's messages
            //% "Search in this room"
            title: qsTrId("rustrx-he-room-search")
            description: page.roomName
        }
        SearchField {
            width: parent.width
            //: room search field: what it finds (message text, a sender's name or user ID)
            //% "Text, name or user ID"
            placeholderText: qsTrId("rustrx-la-room-search-placeholder")
            inputMethodHints: Qt.ImhNoAutoUppercase
            text: page.typed
            onTextChanged: page.typed = text
            Component.onCompleted: forceActiveFocus()
            EnterKey.iconSource: "image://theme/icon-m-enter-close"
            EnterKey.onClicked: focus = false
        }
        TextSwitch {
            //: room search switch: lists only the messages that mention you
            //% "Only mentions of you"
            text: qsTrId("rustrx-la-room-search-mentions")
            checked: page.mentionsOnly
            automaticCheck: false
            onClicked: page.mentionsOnly = !page.mentionsOnly
        }
    }

    SilicaListView {
        id: list
        anchors { top: top.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        model: page.results
        // no current row: the view gives the focus to its current item
        currentIndex: -1
        onCurrentIndexChanged: if (currentIndex !== -1) currentIndex = -1

        delegate: BackgroundItem {
            id: row
            readonly property var m: modelData
            width: list.width
            height: column.height + 2 * Theme.paddingMedium
            onClicked: page.open(m.event_id)

            Column {
                id: column
                x: Theme.horizontalPageMargin
                y: Theme.paddingMedium
                width: parent.width - 2 * x

                // who wrote it, and when
                Label {
                    width: parent.width
                    truncationMode: TruncationMode.Fade
                    font.pixelSize: Theme.fontSizeSmall
                    color: row.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                    // the name in the person's colour, as in the chat
                    textFormat: Text.StyledText
                    text: SenderColours.styledName(row.m.sender_name || row.m.sender, row.m.sender, app.senderColours)
                          + " · " + Markup.escaped(Format.formatDate(new Date(row.m.ts), Formatter.TimepointRelative))
                }
                Label {
                    width: parent.width
                    maximumLineCount: 2
                    wrapMode: Text.Wrap
                    elide: Text.ElideRight
                    textFormat: Text.StyledText
                    color: row.highlighted ? Theme.highlightColor : Theme.primaryColor
                    // the match lit, as in the search across rooms (the
                    // author, 12-04); the whole typed text is the match here
                    text: rustrx.emojify(SearchAll.shown(row.m.body || "", page.litWords, Tunables.messageSearchLead, Theme.highlightColor),
                                         Math.round(font.pixelSize * Tunables.emojiScaleList))
                }
            }
        }

        // older messages: a button, then a stop while they come; nothing
        // more once the room's start is in
        footer: Column {
            width: list.width
            visible: page.asking
            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                size: BusyIndicatorSize.Small
                running: page.running
                visible: running
            }
            PageButton {
                visible: !page.atStart
                text: page.running
                      //: room search: stops loading older messages
                      //% "Stop"
                      ? qsTrId("rustrx-bt-search-stop")
                      //: room search: loads older messages of the room and searches them too
                      //% "Search older messages"
                      : qsTrId("rustrx-bt-search-older")
                onClicked: page.running ? page.stop() : page.start()
            }
            Label {
                visible: page.atStart
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                topPadding: Theme.paddingLarge
                bottomPadding: Theme.paddingLarge
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                //: room search: all of the room's messages are loaded and searched
                //% "Searched back to the start of the room"
                text: qsTrId("rustrx-la-room-search-start")
            }
        }

        ViewPlaceholder {
            enabled: page.asking && page.results.length === 0 && !debounce.running && !page.running
            //: room search: nothing matches what was typed
            //% "No messages found"
            text: qsTrId("rustrx-la-room-search-none")
            //: room search, under No messages found
            //% "Only the messages loaded so far are searched."
            hintText: qsTrId("rustrx-la-room-search-none-hint")
        }

        VerticalScrollDecorator { }
    }
}
