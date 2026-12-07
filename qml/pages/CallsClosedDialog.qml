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

// An Element Call started where the room lets only moderators take part,
// by someone who may change that ("calls_closed", call.rs): what it
// means, and accepting opens calls to everyone and starts the call
// (app.startElementCall: call_start with allow_calls). Going back starts
// the call as it is, the permissions unchanged (the author, 12-07), where
// we may take part ourselves; else it starts nothing. The room's
// permissions page has the same choice ("Take part in calls").
Dialog {
    id: dialog

    property string roomId
    // the levels keep us out too: no call without opening them
    property bool ownBlocked

    // started once the dialog is gone: the call page cannot be pushed
    // during the dialog's own transition (C2 12-06: "cannot push while
    // transition is in progress", the call ran without its page)
    property bool started
    onStatusChanged: {
        if (status !== PageStatus.Inactive || started) return
        if (result === DialogResult.Accepted) {
            started = true
            app.startElementCall(roomId, true)
        } else if (result === DialogResult.Rejected && !ownBlocked) {
            started = true
            app.startElementCall(roomId, false)
        }
    }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height + Theme.paddingLarge

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingLarge

            DialogHeader {
                //: accepting lets everyone in the room take part in calls, then starts the call
                //% "Allow and call"
                acceptText: qsTrId("rustrx-he-calls-closed-accept")
                cancelText: dialog.ownBlocked ? defaultCancelText
                            //: the dialog's back side: starts the call without changing the room's permissions
                            //% "Call anyway"
                            : qsTrId("rustrx-he-calls-closed-anyway")
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeLarge
                color: Theme.highlightColor
                //% "Calls are for moderators here"
                text: qsTrId("rustrx-he-calls-closed")
            }

            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * x
                wrapMode: Text.Wrap
                color: Theme.highlightColor
                //: the dialog before a call in a room whose permissions keep members out of calls
                //% "Everyone who joins a call posts a note to the room that they are in it, and this room lets only moderators do that. The others could not join your call. Allow calls for everyone? This changes the room's permissions (Roles and permissions, Take part in calls)."
                text: qsTrId("rustrx-la-calls-closed-why")
            }
        }

        VerticalScrollDecorator { }
    }
}
