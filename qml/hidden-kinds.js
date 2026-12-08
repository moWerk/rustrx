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

// "Hide joins, leaves and changes" (Settings > App > Chat view) by kind,
// and a room's own choice over it (its page): what open_room's `hide`
// gets (the core's hidden_mask). Plain functions for tests/.

// the kinds, in the order the settings list them
var all = ["joins", "invites", "knocks", "profiles", "room"]

// the kinds the setting keeps out: a space-separated list ("" none)
function parse(text) {
    var out = []
    var words = String(text || "").split(/\s+/)
    for (var i = 0; i < all.length; i++)
        if (words.indexOf(all[i]) >= 0) out.push(all[i])
    return out
}

// the list with kind put in or taken out, in the settings' order
function toggled(text, kind) {
    var now = parse(text)
    var at = now.indexOf(kind)
    if (at >= 0) now.splice(at, 1)
    else if (all.indexOf(kind) >= 0) now.push(kind)
    return parse(now.join(" ")).join(" ")
}

// a room's choice from the JSON map the setting keeps ("" the default)
function roomChoice(json, roomId) {
    var map = {}
    try { map = JSON.parse(json || "{}") } catch (e) {}
    var c = map[roomId]
    return c === "show" || c === "hide" ? c : ""
}

// the map with the room's choice set; "" (Default) removes it
function withRoomChoice(json, roomId, choice) {
    var map = {}
    try { map = JSON.parse(json || "{}") } catch (e) {}
    if (choice === "show" || choice === "hide") map[roomId] = choice
    else delete map[roomId]
    return JSON.stringify(map)
}

// what a room hides: its own "show" nothing, its own "hide" the kinds the
// settings name (all of them when none is named), else the settings'
// kinds while the switch is on
function forRoom(on, kindsText, choice) {
    if (choice === "show") return []
    var kinds = parse(kindsText)
    if (choice === "hide") return kinds.length ? kinds : all.slice()
    return on ? kinds : []
}
