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

// Asks before inviting someone whose profile the server did not give
// (the core's "invite_unknown"): a mistyped ID, an account that does not
// exist, or a server that will not tell. The invitation goes on accepted,
// with the reason given in the first place.
Dialog {
    id: dialog

    property string roomId
    property string userId
    property string reason

    onAccepted: {
        var c = { cmd: "invite", room_id: roomId, user_id: userId }
        if (reason.length) c.reason = reason
        rustrx.command(c)
    }

    Column {
        width: parent.width
        spacing: Theme.paddingLarge

        DialogHeader {
            acceptText: qsTrId("rustrx-dh-invite")
        }
        Note {
            //: %1 the Matrix id someone typed to invite (@name:server)
            //% "Rustrx could not find a profile for %1. The ID may be mistyped, or the account may not exist. Invite anyway?"
            text: qsTrId("rustrx-la-invite-unknown").arg(dialog.userId)
        }
    }
}
