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

// The debug log into the Rustrx testing room (LogPostDialog): put together
// anonymised (rustrx.shareableLog), then posted by the shown account
// (the core's post_log: joined first where it is no member, the file sent
// with the note as its caption). Held by the window: the dialog is gone
// once accepted, and the user may leave Settings while it uploads. Posted:
// a notification that opens the room (Service.notifyLogPosted); failed:
// the app's error line (friendlyError, post_log).
QtObject {
    id: logPost

    // the public testing room (the author, 12-03)
    readonly property string publicRoom: "#rustrx-testing:matrix.org"
    // dev only: a room of one's own in its place, for tests (never post
    // into the public room from a test); held only in dev mode (DebugValue)
    //   dconf write /apps/harbour-rustrx/debugLogRoom "'!room:server'"
    property DebugValue override: DebugValue { name: "debugLogRoom"; defaultValue: "" }
    readonly property string target: String(override.value || "").length ? String(override.value) : publicRoom

    // a post is under way: the dialog cannot send a second one meanwhile
    property bool busy
    // whose post it is (the shown account when it began)
    property int account: -1

    function post(room, note) {
        if (busy) return
        if (!rustrx.loggedIn) {
            //% "Not posted: no account is logged in."
            app.showError(qsTrId("rustrx-no-log-no-account"))
            return
        }
        var path = rustrx.shareableLog()
        if (path === "") {
            //% "Not posted: the debug log could not be put together."
            app.showError(qsTrId("rustrx-no-log-not-collected"))
            return
        }
        busy = true
        account = rustrx.accountKey
        console.log("debug log: posting to", room)
        var c = { cmd: "post_log", target: room, path: path }
        if (String(note || "").trim().length) c.caption = String(note).trim()
        rustrx.command(c)
    }

    property Connections events: Connections {
        target: rustrx
        onLogPosted: {
            if (!logPost.busy) return
            logPost.busy = false
            serviceBridge.call("notifyLogPosted", [logPost.account, roomId])
        }
        onErrorOccurred: if (cmd === "post_log") logPost.busy = false
    }
}
