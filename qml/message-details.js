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
.pragma library

// What a tap on a message shows in place of its time line
// (MessageDelegate, Jolla Messages' pattern). Plain functions, so tests/
// can run them under node.

// an own message's checks in its time line (the author, 12-03): "sending"
// (the clock: not yet on the server), "sent" (one check: the server took
// it, its copy has not come back through the sync, the core's local_echo),
// "room" (two: it is in the room), "read" (two in green: another member's
// receipt sits on it or a newer row, or they wrote after it: the model's
// othersReadFrom, from this row on); "" for others' messages and a failed
// send (its own mark). m: the row's is_own, send_state, local_echo
function sendMark(m, row, readFrom) {
    if (!m || m.is_own !== true) return ""
    if (m.send_state === "sending") return "sending"
    if (m.send_state !== "sent") return ""
    if (readFrom >= 0 && row >= readFrom) return "read"
    return m.local_echo === true ? "sent" : "room"
}

// the encryption line: "unverified" (a device its owner did not verify),
// "shared" (its key came in the room's history someone shared at the
// invitation, MSC4268: who, in place of "unverifiable"), "unverifiable"
// (no way to check, e.g. a key from backup), "clear" (not encrypted),
// "encrypted"; "" while the room's state is not known. The shield and
// sharedBy (a user ID) are the core's (serialize.rs): the SDK gives no
// shield in an unencrypted room and red SentInClear for a clear event in
// an encrypted one
function trust(shield, roomEncrypted, sharedBy) {
    var s = String(shield || "")
    if (s === "red:SentInClear") return "clear"
    if (s.indexOf("red") === 0) return "unverified"
    if (sharedBy && String(sharedBy).length) return "shared"
    if (s.indexOf("grey") === 0) return "unverifiable"
    if (roomEncrypted === true) return "encrypted"
    if (roomEncrypted === false) return "clear"
    return ""
}

// the date with its year from a year back on, as Jolla Messages has it
// (formatDetailedDate: DateFull, else DateFullWithoutYear)
function withYear(ts, now) {
    return now - ts >= 365 * 24 * 3600 * 1000
}

// A picture, video, sticker or file opens (plays, loads) at a tap on it
// only; a tap elsewhere on its row, its time line, shows the details as on
// a text message (the author, 12-03). Sounds and places keep the whole row
function splitsTaps(type) {
    return type === "image" || type === "video" || type === "sticker" || type === "file" || type === "gallery"
}

// the tap at x, y (the row's coordinates) on the rectangle r: { x, y, w, h }
function inside(r, x, y) {
    return !!r && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h
}

// the widest the time line and the details get: on a row with a tap of
// its own on its content, the widest of what it shows (the picture, the
// file's line, a caption, a quote), so they never widen the message; on
// the rest, and before anything is laid out, the bubble's innerMax
function lineMax(type, innerMax, widths) {
    if (!splitsTaps(type)) return innerMax
    var w = 0
    for (var i = 0; i < widths.length; i++) w = Math.max(w, widths[i] || 0)
    return w > 0 ? Math.min(innerMax, w) : innerMax
}
