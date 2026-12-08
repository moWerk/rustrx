// SPDX-License-Identifier: GPL-3.0-or-later
.pragma library

// The sounds of rings and messages (App > Notifications, and a room's own on
// its page). "" is the phone's own sound (Settings > Sounds), which the
// notification's category plays through lipstick as before. A chosen file
// is played by Rustrx through ngfd, in the same event (voip_ringtone for a
// ring, chat_exists for a message) with only its sound.filename given, so
// the ringer volume, the silent profile and the event's other rules stay
// ngfd's (Service.qml).

// the phone's tones, the only files taken: a file named anywhere else (a
// value another app wrote, a tone uninstalled since) is the phone's sound
var toneDir = "/usr/share/sounds/"
function usable(file) {
    return typeof file === "string" && file.indexOf(toneDir) === 0 && file.indexOf("/../") < 0
        && /\.(ogg|wav|mp3)$/i.test(file)
}

// the rooms' own sounds, as kept (the private setting roomTones): an object
// by roomKey; anything else read as none
function parse(json) {
    try {
        var m = JSON.parse(json || "{}")
        return m && typeof m === "object" && !Array.isArray(m) ? m : {}
    } catch (e) {
        return {}
    }
}

// a room of an account, by its user id: one room can be in two accounts
function roomKey(userId, roomId) {
    return userId + "|" + roomId
}

// kind: "ring" or "message"
function roomTone(map, userId, roomId, kind) {
    var own = map[roomKey(userId, roomId)]
    return own && typeof own[kind] === "string" ? own[kind] : ""
}

// the map with a room's sound of one kind set ("" removes it, and a room
// with none left goes), as JSON to keep
function withRoomTone(map, userId, roomId, kind, file) {
    var k = roomKey(userId, roomId)
    var own = {}
    var old = map[k] || {}
    for (var f in old) own[f] = old[f]
    if (file) own[kind] = file
    else delete own[kind]
    var all = {}
    for (var r in map) all[r] = map[r]
    if (Object.keys(own).length) all[k] = own
    else delete all[k]
    return JSON.stringify(all)
}

// the sound a ring or a message plays: the room's own, else the app's,
// else "" (the phone's)
function toneFor(map, userId, roomId, kind, appTone) {
    var own = roomTone(map, userId, roomId, kind)
    if (usable(own)) return own
    return usable(appTone) ? appTone : ""
}

// a tone's name where the phone's list has none: its file name without
// the folder and the ending
function fallbackName(file) {
    var name = String(file || "")
    name = name.slice(name.lastIndexOf("/") + 1)
    var dot = name.lastIndexOf(".")
    return (dot > 0 ? name.slice(0, dot) : name).replace(/_/g, " ")
}
