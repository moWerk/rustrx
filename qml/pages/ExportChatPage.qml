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
import "../transcript.js" as Transcript

// Export chat (the room page's line, 0.9.3): the whole chat, paged back
// from the server, into a new folder in Documents as text, a web page and
// JSON, its pictures and files beside them when asked (the core's
// export_chat_full, chat_export.rs). Laid out as the room keys page
// (KeysPage). Leaving the page while it runs stops it, and its folder goes.
Page {
    id: page

    property string roomId
    property string roomName
    // this export's number; 0 while none runs
    property real ask: 0
    property int messages
    property int files
    property real oldest
    property string result
    property string error
    property alias withMediaChecked: withMedia.checked

    function start() {
        page.result = ""; page.error = ""
        page.messages = 0; page.files = 0; page.oldest = 0
        page.ask = Date.now() % 1000000000
        rustrx.command({ cmd: "export_chat_full", room_id: roomId, folder: StandardPaths.documents,
                         room_name: roomName, day: Transcript.day(Date.now()), media: withMedia.checked, ask: page.ask })
    }
    function stop() {
        if (page.ask > 0) rustrx.command({ cmd: "export_chat_stop", ask: page.ask })
        page.ask = 0
    }
    Component.onDestruction: stop()

    Connections {
        target: rustrx
        onChatExportProgress: {
            if (ev.ask !== page.ask) return
            page.messages = ev.messages
            page.files = ev.media
            page.oldest = ev.oldest
        }
        onChatExportDone: {
            if (ev.ask !== page.ask) return
            page.ask = 0
            if (!ev.path) return
            page.result = qsTrId("rustrx-no-saved").arg(ev.path)
            if (ev.complete === false)
                //: export chat: the export reached its limit; %1 the day of its oldest message
                //% "It stops at %1: older messages are not in it."
                page.result += "\n" + qsTrId("rustrx-la-export-chat-limit").arg(rustrx.formatDate(page.oldest))
        }
        onErrorOccurred: {
            if (cmd !== "export_chat_full" || page.ask === 0) return
            page.ask = 0
            page.error = app.friendlyError(cmd, message)
        }
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingMedium

            PageHeader {
                title: qsTrId("rustrx-bt-export-chat")
            }

            Note {
                kind: "intro"
                //: export chat page: what the export does
                //% "The whole chat, back to its first message, goes into a new folder in Documents: as plain text, as a web page and as JSON. Leaving this page stops it."
                text: qsTrId("rustrx-la-export-chat-full")
            }

            TextSwitch {
                id: withMedia
                // off by default (the author, D3): a large chat's files are many MB
                checked: false
                enabled: page.ask === 0
                //: export chat page: the pictures and files of the chat go into the folder too
                //% "Pictures and files too"
                text: qsTrId("rustrx-la-export-chat-media")
                //: export chat page, under the switch
                //% "They are downloaded again, which takes a while in a large chat."
                description: qsTrId("rustrx-la-export-chat-media-hint")
            }

            PageButton {
                visible: page.ask === 0
                //: export chat page: starts the export
                //% "Export"
                text: qsTrId("rustrx-he-export-chat-accept")
                onClicked: page.start()
            }
            PageButton {
                visible: page.ask > 0
                //: export chat page: stops the running export, nothing is kept
                //% "Stop"
                text: qsTrId("rustrx-bt-export-chat-stop")
                onClicked: page.stop()
            }

            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                running: page.ask > 0
                visible: running
                size: BusyIndicatorSize.Medium
            }

            Note {
                kind: "status"
                visible: page.ask > 0
                text: page.oldest > 0
                      //: export chat page while it runs: %1 messages so far, %2 files so far, %3 the day of the oldest so far
                      //% "%1 messages, %2 files, back to %3"
                      ? qsTrId("rustrx-la-export-chat-progress").arg(page.messages).arg(page.files).arg(rustrx.formatDate(page.oldest))
                      : ""
            }
            Note {
                kind: "status"
                text: page.result
            }
            Note {
                kind: "error"
                text: page.error
            }
        }

        VerticalScrollDecorator { }
    }
}
